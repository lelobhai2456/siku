#include "ai/pc_actions.h"
#include "json/json.h"
#include "app/utf.h"
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <wincodec.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <vector>

namespace zephyr::actions {

namespace {

bool starts_with(std::string_view s, std::string_view prefix) {
    return s.size() >= prefix.size() && s.substr(0, prefix.size()) == prefix;
}

bool ends_with(std::string_view s, std::string_view suffix) {
    return s.size() >= suffix.size() && s.substr(s.size() - suffix.size()) == suffix;
}

bool contains(std::string_view s, std::string_view sub) {
    return s.find(sub) != std::string_view::npos;
}

std::string strip_leading_polite(std::string lower) {
    static const char* kPrefixes[] = {
        "hey siku", "ok siku", "okay siku", "hi siku", "siku",
        "hey zephyr", "zephyr", "please", "can you", "could you", "kindly", "would you", "now"
    };
    bool changed = true;
    while (changed) {
        changed = false;
        for (const char* p : kPrefixes) {
            std::string_view pv(p);
            if (starts_with(lower, pv)) {
                size_t next = pv.size();
                if (next < lower.size() && (lower[next] == ' ' || lower[next] == ',')) {
                    while (next < lower.size() && (lower[next] == ' ' || lower[next] == ',')) ++next;
                    lower.erase(0, next);
                    lower = trim_copy(lower);
                    changed = true;
                }
            }
        }
    }
    while (!lower.empty() && (lower.back() == '.' || lower.back() == '!' || lower.back() == '?')) {
        lower.pop_back();
    }
    return trim_copy(lower);
}

std::string url_encode(std::string_view s) {
    std::string out;
    out.reserve(s.size() * 2);
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else if (c == ' ') {
            out.push_back('+');
        } else {
            char buf[4];
            std::snprintf(buf, sizeof(buf), "%%%02X", c);
            out += buf;
        }
    }
    return out;
}

void tap_vk(WORD vk, int repeat = 1) {
    for (int i = 0; i < repeat; ++i) {
        keybd_event(static_cast<BYTE>(vk), 0, 0, 0);
        keybd_event(static_cast<BYTE>(vk), 0, KEYEVENTF_KEYUP, 0);
    }
}

void send_unicode_text(const std::string& utf8) {
    std::wstring w = utf8_to_wide(utf8);
    if (w.empty()) return;
    std::vector<INPUT> inputs;
    inputs.reserve(w.size() * 2);
    for (wchar_t ch : w) {
        if (ch == L'\r') continue;
        if (ch == L'\n') {
            INPUT down{}; down.type = INPUT_KEYBOARD; down.ki.wVk = VK_RETURN;
            INPUT up = down; up.ki.dwFlags = KEYEVENTF_KEYUP;
            inputs.push_back(down); inputs.push_back(up);
            continue;
        }
        INPUT down{}; down.type = INPUT_KEYBOARD; down.ki.wScan = ch; down.ki.dwFlags = KEYEVENTF_UNICODE;
        INPUT up = down; up.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
        inputs.push_back(down); inputs.push_back(up);
    }
    if (!inputs.empty()) SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
}

WORD parse_single_key(const std::string& k) {
    if (k == "ctrl" || k == "control") return VK_CONTROL;
    if (k == "alt") return VK_MENU;
    if (k == "shift") return VK_SHIFT;
    if (k == "win" || k == "windows" || k == "meta") return VK_LWIN;
    if (k == "enter" || k == "return") return VK_RETURN;
    if (k == "tab") return VK_TAB;
    if (k == "esc" || k == "escape") return VK_ESCAPE;
    if (k == "space") return VK_SPACE;
    if (k == "backspace" || k == "bs") return VK_BACK;
    if (k == "delete" || k == "del") return VK_DELETE;
    if (k == "up") return VK_UP;
    if (k == "down") return VK_DOWN;
    if (k == "left") return VK_LEFT;
    if (k == "right") return VK_RIGHT;
    if (k == "home") return VK_HOME;
    if (k == "end") return VK_END;
    if (k == "pgup" || k == "pageup") return VK_PRIOR;
    if (k == "pgdn" || k == "pagedown") return VK_NEXT;
    if (k == "f4") return VK_F4;
    if (k == "f5") return VK_F5;
    if (k == "f11") return VK_F11;
    if (k.size() == 1) {
        char c = k[0];
        if (c >= 'a' && c <= 'z') return static_cast<WORD>(c - 'a' + 'A');
        if (c >= '0' && c <= '9') return static_cast<WORD>(c);
    }
    return 0;
}

bool send_hotkey_combo(std::string_view combo, int repeat = 1) {
    std::vector<WORD> keys;
    std::string l = to_lower_ascii(trim_copy(combo));
    size_t start = 0;
    while (start <= l.size()) {
        size_t plus = l.find('+', start);
        std::string tok = trim_copy(plus == std::string::npos ? std::string_view(l).substr(start) : std::string_view(l).substr(start, plus - start));
        if (!tok.empty()) {
            WORD vk = parse_single_key(tok);
            if (vk == 0) return false;
            keys.push_back(vk);
        }
        if (plus == std::string::npos) break;
        start = plus + 1;
    }
    if (keys.empty()) return false;
    bool ok = false;
    for (int r = 0; r < repeat; ++r) {
        std::vector<INPUT> inputs;
        for (WORD vk : keys) {
            INPUT in{}; in.type = INPUT_KEYBOARD; in.ki.wVk = vk;
            inputs.push_back(in);
        }
        for (auto it = keys.rbegin(); it != keys.rend(); ++it) {
            INPUT in{}; in.type = INPUT_KEYBOARD; in.ki.wVk = *it; in.ki.dwFlags = KEYEVENTF_KEYUP;
            inputs.push_back(in);
        }
        ok = SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT)) > 0 || ok;
        if (repeat > 1) Sleep(80);
    }
    return ok;
}

std::wstring get_known_folder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    std::wstring res;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p)) && p) {
        res = p;
        CoTaskMemFree(p);
    }
    return res;
}

bool has_any_ext(std::string_view lower_name, const char* const* exts, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        if (ends_with(lower_name, exts[i])) return true;
    }
    return false;
}

// Fast recursive filesystem finder (depth-capped for instant HDD/SSD response!)
std::wstring find_file_recursive(
    const std::wstring& root,
    const std::string& query_lower,
    const char* const* exts,
    size_t ext_count,
    bool dirs_only,
    int max_depth
) {
    if (root.empty() || max_depth < 0) return {};
    std::wstring pat = root + L"\\*";
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pat.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return {};

    std::vector<std::wstring> subdirs;
    std::wstring exact_or_prefix;
    std::wstring substr_hit;

    do {
        std::wstring name(fd.cFileName);
        if (name == L"." || name == L"..") continue;
        bool is_dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        std::string nl = to_lower_ascii(wide_to_utf8(name));

        if (is_dir) {
            if (dirs_only && contains(nl, query_lower)) {
                exact_or_prefix = root + L"\\" + name;
                break;
            }
            if (max_depth > 0) subdirs.push_back(root + L"\\" + name);
        } else if (!dirs_only) {
            if (ext_count > 0 && !has_any_ext(nl, exts, ext_count)) continue;
            if (query_lower.empty()) {
                substr_hit = root + L"\\" + name;
                break;
            }
            if (starts_with(nl, query_lower)) {
                exact_or_prefix = root + L"\\" + name;
                break;
            }
            if (substr_hit.empty() && contains(nl, query_lower)) {
                substr_hit = root + L"\\" + name;
            }
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);

    if (!exact_or_prefix.empty()) return exact_or_prefix;
    if (!substr_hit.empty()) return substr_hit;
    for (const auto& sd : subdirs) {
        std::wstring hit = find_file_recursive(sd, query_lower, exts, ext_count, dirs_only, max_depth - 1);
        if (!hit.empty()) return hit;
    }
    return {};
}

// Search Start Menu .lnk shortcuts so Siku can launch ANY installed Windows app by name!
std::wstring find_start_menu_app(const std::string& app_name) {
    std::string q = to_lower_ascii(trim_copy(app_name));
    if (q.empty()) return {};
    static const char* kLnk[] = { ".lnk" };
    std::wstring roots[] = {
        get_known_folder(FOLDERID_Programs),
        get_known_folder(FOLDERID_CommonPrograms),
        get_known_folder(FOLDERID_Desktop)
    };
    for (const auto& r : roots) {
        std::wstring hit = find_file_recursive(r, q, kLnk, 1, false, 2);
        if (!hit.empty()) return hit;
    }
    return {};
}

// Focus Chrome (if running) so tab shortcuts like Ctrl+W / Ctrl+Shift+T hit the right window!
HWND find_window_by_exe(const std::string& exe_substring) {
    struct Ctx { std::string target; HWND found = nullptr; };
    Ctx ctx{ to_lower_ascii(exe_substring), nullptr };

    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        if (!IsWindowVisible(hwnd)) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == 0) return TRUE;
        HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!hp) return TRUE;
        wchar_t path[MAX_PATH]{};
        DWORD sz = MAX_PATH;
        BOOL ok = QueryFullProcessImageNameW(hp, 0, path, &sz);
        CloseHandle(hp);
        if (!ok) return TRUE;
        std::string p = to_lower_ascii(wide_to_utf8(path));
        auto* c = reinterpret_cast<Ctx*>(lp);
        if (p.find(c->target) != std::string::npos) {
            c->found = hwnd;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
    return ctx.found;
}

bool close_app_by_name(const std::string& name, HWND self_hwnd, std::string& msg_out) {
    std::string l = to_lower_ascii(trim_copy(name));
    if (l.empty() || l == "explorer" || l == "windows" || l == "system" || l == "csrss" || l == "dwm") {
        msg_out = "Refused to close protected system process.";
        return false;
    }
    std::string exe_key = l;
    if (l == "calculator" || l == "calc") exe_key = "calculator";
    else if (l == "browser" || l == "chrome") exe_key = "chrome.exe";
    else if (l == "edge") exe_key = "msedge.exe";
    else if (l == "notepad") exe_key = "notepad.exe";
    else if (l == "paint") exe_key = "mspaint.exe";
    else if (l == "vscode" || l == "vs code" || l == "code") exe_key = "code.exe";
    else if (l == "vlc") exe_key = "vlc.exe";
    else if (l == "spotify") exe_key = "spotify.exe";
    else if (l == "discord") exe_key = "discord.exe";
    else if (l == "telegram") exe_key = "telegram.exe";
    else if (l == "task manager") exe_key = "taskmgr.exe";

    int closed = 0;
    struct CloseCtx { std::string key; HWND self; int* count; };
    CloseCtx ctx{ exe_key, self_hwnd, &closed };

    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<CloseCtx*>(lp);
        if (hwnd == c->self || !IsWindowVisible(hwnd)) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == 0) return TRUE;
        HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!hp) return TRUE;
        wchar_t path[MAX_PATH]{};
        DWORD sz = MAX_PATH;
        BOOL ok = QueryFullProcessImageNameW(hp, 0, path, &sz);
        CloseHandle(hp);
        if (!ok) return TRUE;
        std::string p = to_lower_ascii(wide_to_utf8(path));
        if (p.find(c->key) != std::string::npos) {
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
            ++(*c->count);
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    if (closed > 0) {
        msg_out = "Closed " + name + " (" + std::to_string(closed) + " window" + (closed > 1 ? "s" : "") + ").";
        return true;
    }
    msg_out = "Could not find a running window for " + name + ".";
    return false;
}

bool set_master_volume_percent(int percent) {
    percent = std::clamp(percent, 0, 100);
    IMMDeviceEnumerator* en = nullptr;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                  __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&en));
    if (FAILED(hr) || !en) return false;
    IMMDevice* dev = nullptr;
    hr = en->GetDefaultAudioEndpoint(eRender, eConsole, &dev);
    en->Release();
    if (FAILED(hr) || !dev) return false;
    IAudioEndpointVolume* vol = nullptr;
    hr = dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&vol));
    dev->Release();
    if (FAILED(hr) || !vol) return false;
    hr = vol->SetMasterVolumeLevelScalar(static_cast<float>(percent) / 100.0f, nullptr);
    vol->Release();
    return SUCCEEDED(hr);
}

bool set_master_mute(bool mute) {
    IMMDeviceEnumerator* en = nullptr;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                  __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&en));
    if (FAILED(hr) || !en) return false;
    IMMDevice* dev = nullptr;
    hr = en->GetDefaultAudioEndpoint(eRender, eConsole, &dev);
    en->Release();
    if (FAILED(hr) || !dev) return false;
    IAudioEndpointVolume* vol = nullptr;
    hr = dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&vol));
    dev->Release();
    if (FAILED(hr) || !vol) return false;
    hr = vol->SetMute(mute ? TRUE : FALSE, nullptr);
    vol->Release();
    return SUCCEEDED(hr);
}

bool has_local_media_ext(std::string_view lower_name) {
    static const char* kMedia[] = {
        ".mp3", ".wav", ".flac", ".m4a", ".ogg", ".wma", ".aac",
        ".mp4", ".mkv", ".webm", ".avi", ".mov", ".wmv"
    };
    return has_any_ext(lower_name, kMedia, std::size(kMedia));
}

bool has_local_file_ext(std::string_view lower_name) {
    static const char* kDoc[] = {
        ".pdf", ".txt", ".doc", ".docx", ".xls", ".xlsx", ".ppt", ".pptx",
        ".png", ".jpg", ".jpeg", ".gif", ".bmp", ".webp", ".zip", ".rar", ".7z",
        ".exe", ".msi", ".py", ".cpp", ".c", ".js", ".html", ".css", ".json"
    };
    return has_local_media_ext(lower_name) || has_any_ext(lower_name, kDoc, std::size(kDoc));
}

bool looks_like_web_url(std::string_view s) {
    if (s.empty()) return false;
    // Real web URLs don't contain spaces or local file extensions like .mp3/.mp4 (even if filename contains "(site.com)"!)
    if (s.find(' ') != std::string_view::npos) return false;
    if (has_local_file_ext(s)) return false;
    if (starts_with(s, "http://") || starts_with(s, "https://")) return true;
    static const char* kTlds[] = { ".com", ".org", ".net", ".io", ".dev", ".co", ".in", ".tv", ".me" };
    for (const char* tld : kTlds) {
        size_t pos = s.find(tld);
        if (pos != std::string_view::npos) {
            size_t after = pos + std::strlen(tld);
            if (after == s.size() || s[after] == '/') return true;
        }
    }
    return false;
}

bool launch_browser_url(HWND parent_hwnd, const std::string& browser_exe, const std::string& url) {
    // Always quote URL argument so Chrome NEVER splits spaces/parentheses into multiple tabs!
    std::wstring wurl = utf8_to_wide(url);
    if (!browser_exe.empty()) {
        std::wstring quoted = L"\"" + wurl + L"\"";
        HINSTANCE r = ShellExecuteW(parent_hwnd, L"open", utf8_to_wide(browser_exe).c_str(), quoted.c_str(), nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(r) > 32) return true;
    }
    HINSTANCE r = ShellExecuteW(parent_hwnd, L"open", wurl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(r) > 32;
}

// Reliably plays a local audio/video file on Windows 10/11.
// Windows 11 UWP Media Player (AppX DelegateExecute) can silently fail to auto-play when launched
// right after Explorer steals focus, so prefer VLC (if installed) -> wmplayer.exe -> default shell handler.
bool launch_media_file(HWND parent_hwnd, const std::wstring& file_path) {
    std::wstring quoted = L"\"" + file_path + L"\"";
    const wchar_t* players[] = {
        L"C:\\Program Files\\VideoLAN\\VLC\\vlc.exe",
        L"C:\\Program Files (x86)\\VideoLAN\\VLC\\vlc.exe",
        L"C:\\Program Files (x86)\\Windows Media Player\\wmplayer.exe",
        L"C:\\Program Files\\Windows Media Player\\wmplayer.exe"
    };
    for (const wchar_t* exe : players) {
        if (GetFileAttributesW(exe) != INVALID_FILE_ATTRIBUTES) {
            std::wstring cmd_args = (std::wstring(exe).find(L"vlc.exe") != std::wstring::npos)
                ? quoted
                : (L"/play " + quoted);
            HINSTANCE r = ShellExecuteW(parent_hwnd, L"open", exe, cmd_args.c_str(), nullptr, SW_SHOWNORMAL);
            if (reinterpret_cast<INT_PTR>(r) > 32) return true;
        }
    }
    HINSTANCE r = ShellExecuteW(parent_hwnd, L"play", file_path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(r) > 32) return true;
    r = ShellExecuteW(parent_hwnd, nullptr, file_path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(r) > 32;
}

bool open_notepad_with_text(HWND parent_hwnd, const std::string& text, const std::string& ext, std::wstring& out_path) {
    std::wstring desk = get_known_folder(FOLDERID_Desktop);
    if (desk.empty()) desk = L".";
    std::time_t now = std::time(nullptr);
    std::tm tm_buf{};
    localtime_s(&tm_buf, &now);
    wchar_t fname[128];
    std::wstring wext = utf8_to_wide(ext.empty() ? ".txt" : ext);
    if (!wext.empty() && wext[0] != L'.') wext.insert(wext.begin(), L'.');
    std::swprintf(fname, 128, L"\\Siku_%04d%02d%02d_%02d%02d%02d%s",
                  tm_buf.tm_year + 1900, tm_buf.tm_mon + 1, tm_buf.tm_mday,
                  tm_buf.tm_hour, tm_buf.tm_min, tm_buf.tm_sec, wext.c_str());
    out_path = desk + fname;
    HANDLE hf = CreateFileW(out_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    WriteFile(hf, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
    CloseHandle(hf);
    std::wstring arg = L"\"" + out_path + L"\"";
    HINSTANCE r = ShellExecuteW(parent_hwnd, L"open", L"notepad.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(r) > 32;
}

bool save_screenshot_png(std::wstring& out_path) {
    int w = GetSystemMetrics(SM_CXSCREEN);
    int h = GetSystemMetrics(SM_CYSCREEN);
    if (w <= 0 || h <= 0) return false;
    HDC hdc_scr = GetDC(nullptr);
    HDC hdc_mem = CreateCompatibleDC(hdc_scr);
    HBITMAP hbm = CreateCompatibleBitmap(hdc_scr, w, h);
    HGDIOBJ old = SelectObject(hdc_mem, hbm);
    BitBlt(hdc_mem, 0, 0, w, h, hdc_scr, 0, 0, SRCCOPY);
    SelectObject(hdc_mem, old);
    DeleteDC(hdc_mem);
    ReleaseDC(nullptr, hdc_scr);

    std::wstring pics = get_known_folder(FOLDERID_Pictures);
    if (pics.empty()) pics = L".";
    std::time_t now = std::time(nullptr);
    std::tm tm_buf{};
    localtime_s(&tm_buf, &now);
    wchar_t fname[128];
    std::swprintf(fname, 128, L"\\Siku_Shot_%04d%02d%02d_%02d%02d%02d.png",
                  tm_buf.tm_year + 1900, tm_buf.tm_mon + 1, tm_buf.tm_mday,
                  tm_buf.tm_hour, tm_buf.tm_min, tm_buf.tm_sec);
    out_path = pics + fname;

    IWICImagingFactory* wic = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_IWICImagingFactory, reinterpret_cast<void**>(&wic));
    bool ok = false;
    if (SUCCEEDED(hr) && wic) {
        IWICBitmap* wb = nullptr;
        IWICStream* stream = nullptr;
        IWICBitmapEncoder* enc = nullptr;
        IWICBitmapFrameEncode* frame = nullptr;
        if (SUCCEEDED(wic->CreateBitmapFromHBITMAP(hbm, nullptr, WICBitmapIgnoreAlpha, &wb)) &&
            SUCCEEDED(wic->CreateStream(&stream)) &&
            SUCCEEDED(stream->InitializeFromFilename(out_path.c_str(), GENERIC_WRITE)) &&
            SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
            SUCCEEDED(enc->Initialize(stream, WICBitmapEncoderNoCache)) &&
            SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) &&
            SUCCEEDED(frame->Initialize(nullptr)) &&
            SUCCEEDED(frame->WriteSource(wb, nullptr)) &&
            SUCCEEDED(frame->Commit()) &&
            SUCCEEDED(enc->Commit())) {
            ok = true;
        }
        if (frame) frame->Release();
        if (enc) enc->Release();
        if (stream) stream->Release();
        if (wb) wb->Release();
        wic->Release();
    }
    DeleteObject(hbm);
    return ok;
}

std::string gather_system_info() {
    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof(mem);
    GlobalMemoryStatusEx(&mem);
    double total_gb = static_cast<double>(mem.ullTotalPhys) / (1024.0 * 1024.0 * 1024.0);
    double avail_gb = static_cast<double>(mem.ullAvailPhys) / (1024.0 * 1024.0 * 1024.0);
    SYSTEM_INFO si{};
    GetNativeSystemInfo(&si);
    SYSTEM_POWER_STATUS pwr{};
    GetSystemPowerStatus(&pwr);
    ULARGE_INTEGER free_b{}, total_b{};
    GetDiskFreeSpaceExW(L"C:\\", &free_b, &total_b, nullptr);
    double disk_free_gb = static_cast<double>(free_b.QuadPart) / (1024.0 * 1024.0 * 1024.0);

    char buf[256];
    if (pwr.BatteryFlag != 128 && pwr.BatteryLifePercent <= 100) {
        std::snprintf(buf, sizeof(buf),
                      "RAM: %.1f GB free of %.1f GB (%lu%% used). CPU threads: %lu. C: free: %.1f GB. Battery: %u%%.",
                      avail_gb, total_gb, mem.dwMemoryLoad, si.dwNumberOfProcessors, disk_free_gb, pwr.BatteryLifePercent);
    } else {
        std::snprintf(buf, sizeof(buf),
                      "RAM: %.1f GB free of %.1f GB (%lu%% used). CPU threads: %lu. C: free: %.1f GB.",
                      avail_gb, total_gb, mem.dwMemoryLoad, si.dwNumberOfProcessors, disk_free_gb);
    }
    return buf;
}

std::string current_time_string() {
    std::time_t now = std::time(nullptr);
    std::tm tm_buf{};
    localtime_s(&tm_buf, &now);
    char buf[128];
    std::strftime(buf, sizeof(buf), "It is %I:%M %p on %A, %B %d, %Y.", &tm_buf);
    return buf;
}

std::string get_clipboard_utf8(HWND owner) {
    if (!OpenClipboard(owner)) return {};
    std::string out;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        auto* p = static_cast<const wchar_t*>(GlobalLock(h));
        if (p) { out = wide_to_utf8(p); GlobalUnlock(h); }
    }
    CloseClipboard();
    return out;
}

bool set_clipboard_utf8(HWND owner, const std::string& text) {
    if (!OpenClipboard(owner)) return false;
    EmptyClipboard();
    std::wstring w = utf8_to_wide(text);
    size_t bytes = (w.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    bool ok = false;
    if (mem) {
        void* p = GlobalLock(mem);
        if (p) { memcpy(p, w.c_str(), bytes); GlobalUnlock(mem); SetClipboardData(CF_UNICODETEXT, mem); ok = true; }
        else GlobalFree(mem);
    }
    CloseClipboard();
    return ok;
}

std::string list_folder_brief(const std::wstring& folder) {
    std::wstring pattern = folder + L"\\*";
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return "Could not read folder.";
    std::vector<std::string> items;
    do {
        std::wstring n(fd.cFileName);
        if (n == L"." || n == L"..") continue;
        items.push_back(wide_to_utf8(n));
        if (items.size() >= 18) break;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (items.empty()) return "Folder is empty.";
    std::string out = "Found " + std::to_string(items.size()) + " items: ";
    for (size_t i = 0; i < items.size(); ++i) { if (i > 0) out += ", "; out += items[i]; }
    return out;
}

std::wstring map_app_alias(const std::string& name) {
    std::string l = to_lower_ascii(trim_copy(name));
    if (l == "notepad" || l == "notes" || l == "text editor") return L"notepad.exe";
    if (l == "calc" || l == "calculator") return L"calc.exe";
    if (l == "paint" || l == "mspaint") return L"mspaint.exe";
    if (l == "cmd" || l == "command prompt") return L"cmd.exe";
    if (l == "powershell" || l == "terminal") return L"powershell.exe";
    if (l == "explorer" || l == "file explorer" || l == "files") return L"explorer.exe";
    if (l == "task manager" || l == "taskmgr") return L"taskmgr.exe";
    if (l == "settings" || l == "windows settings") return L"ms-settings:";
    if (l == "chrome" || l == "google chrome") return L"chrome.exe";
    if (l == "edge" || l == "microsoft edge" || l == "browser") return L"msedge.exe";
    if (l == "vscode" || l == "vs code" || l == "code") return L"code";
    if (l == "snipping tool") return L"snippingtool.exe";
    if (l == "control panel") return L"control.exe";
    if (l == "word" || l == "microsoft word") return L"winword.exe";
    if (l == "excel" || l == "microsoft excel") return L"excel.exe";
    if (l == "powerpoint" || l == "ppt") return L"powerpnt.exe";
    if (l == "spotify") return L"spotify:";
    if (l == "whatsapp") return L"whatsapp:";
    if (l == "discord") return L"discord:";
    if (l == "steam") return L"steam:";
    if (l == "vlc") return L"vlc.exe";
    return {};
}

std::wstring map_folder_name(const std::string& name) {
    std::string l = to_lower_ascii(trim_copy(name));
    if (l == "desktop")   return get_known_folder(FOLDERID_Desktop);
    if (l == "downloads" || l == "download") return get_known_folder(FOLDERID_Downloads);
    if (l == "documents" || l == "docs")     return get_known_folder(FOLDERID_Documents);
    if (l == "pictures" || l == "photos")    return get_known_folder(FOLDERID_Pictures);
    if (l == "music" || l == "songs")        return get_known_folder(FOLDERID_Music);
    if (l == "videos" || l == "movies")      return get_known_folder(FOLDERID_Videos);
    if (l == "appdata")                      return get_known_folder(FOLDERID_LocalAppData);
    return {};
}

bool action_needs_confirm(const std::string& action) {
    return action == "run_command" || action == "write_file" ||
           action == "shutdown" || action == "restart" ||
           action == "sleep" || action == "clear_memories";
}

std::string ext_from_hint(std::string_view hint) {
    std::string l = to_lower_ascii(hint);
    if (contains(l, "python") || l == "py") return ".py";
    if (contains(l, "c++") || contains(l, "cpp")) return ".cpp";
    if (contains(l, "javascript") || l == "js") return ".js";
    if (contains(l, "typescript") || l == "ts") return ".ts";
    if (contains(l, "html")) return ".html";
    if (contains(l, "css")) return ".css";
    if (contains(l, "rust") || l == "rs") return ".rs";
    if (contains(l, "java")) return ".java";
    if (contains(l, "sql")) return ".sql";
    if (contains(l, "powershell") || l == "ps1") return ".ps1";
    if (contains(l, "bash") || contains(l, "shell") || l == "sh") return ".sh";
    if (contains(l, "json")) return ".json";
    if (contains(l, " c ") || l == "c") return ".c";
    return ".txt";
}

ActionRequest parse_single_obj(const json::Value& v) {
    ActionRequest req;
    if (!v.is_object()) return req;
    req.action = to_lower_ascii(trim_copy(v.at_path({"action"}).as_string()));
    if (req.action.empty()) return req;
    req.target = v.at_path({"target"}).as_string();
    if (req.target.empty()) {
        if (auto* args = v.get("args"); args && args->is_object()) {
            req.target = args->at_path({"target"}).as_string();
            if (req.target.empty()) req.target = args->at_path({"command"}).as_string();
            if (req.target.empty()) req.target = args->at_path({"url"}).as_string();
            if (req.target.empty()) req.target = args->at_path({"query"}).as_string();
            if (req.target.empty()) req.target = args->at_path({"app"}).as_string();
            if (req.content.empty()) req.content = args->at_path({"content"}).as_string();
            if (req.value < 0) req.value = args->at_path({"value"}).as_int(-1);
        }
    }
    if (req.content.empty()) req.content = v.at_path({"content"}).as_string();
    if (req.value < 0) req.value = v.at_path({"value"}).as_int(-1);
    req.valid = true;
    req.requires_confirm = action_needs_confirm(req.action);
    return req;
}

} // namespace

const char* system_prompt_addendum() {
    return R"(

[SIKU LIVE PC AGENT MODE]
You are Siku, a warm, clever AI assistant with persistent memory and full Windows PC control.
For ONE action reply with JSON:
{"action":"<name>","target":"<value>"}
For MULTIPLE steps reply with JSON:
{"steps":[{"action":"<name>","target":"<value>"}]}
Actions:
- remember (target: fact to save to permanent memory)
- forget (target: keyword to remove from memory)
- list_memories
- chrome_search / chrome_url / youtube_search / play_media (target: video or song name)
- youtube_unsubscribe (target: channel name or empty)
- open_app (ANY installed Windows app name) / close_app (app name)
- open_folder / open_file / play_video / play_music
- open_notepad_write (target: ext, content: text)
- close_tab (value: count) / reopen_tab / new_tab / next_tab / prev_tab / refresh_page
- hotkey (e.g. ctrl+s, ctrl+w, alt+tab) / type_text / window_action (maximize, minimize, restore, close, show_desktop)
- volume_up / volume_down / mute / unmute / volume_set (value: 0-100) / brightness_set (value: 10-100)
- media_play_pause / media_next / media_prev / screenshot / lock_screen / system_info / time
- create_folder / list_files / clipboard_get
- write_file / run_command / sleep / shutdown / restart [confirms]
For normal conversation, answer warmly and concisely without JSON.)";
}

std::pair<std::string, std::string> extract_code_and_ext(std::string_view llm_response, std::string_view topic_hint) {
    size_t fence = llm_response.find("```");
    if (fence != std::string_view::npos) {
        size_t lang_start = fence + 3;
        size_t nl = llm_response.find('\n', lang_start);
        if (nl != std::string_view::npos) {
            std::string lang = trim_copy(llm_response.substr(lang_start, nl - lang_start));
            size_t end_fence = llm_response.find("```", nl + 1);
            std::string_view code = (end_fence != std::string_view::npos)
                ? llm_response.substr(nl + 1, end_fence - (nl + 1))
                : llm_response.substr(nl + 1);
            std::string ext = lang.empty() ? ext_from_hint(topic_hint) : ext_from_hint(lang);
            return { trim_copy(code) + "\n", ext };
        }
    }
    return { trim_copy(llm_response) + "\n", ext_from_hint(topic_hint) };
}

ActionRequest match_fast_action(std::string_view user_text) {
    ActionRequest req;
    std::string raw_trim = trim_copy(user_text);
    std::string clean = strip_leading_polite(to_lower_ascii(raw_trim));
    if (clean.empty()) return req;

    auto set = [&](const char* a, std::string t = "", std::string c = "", int v = -1) {
        req.action = a;
        req.target = std::move(t);
        req.content = std::move(c);
        req.value = v;
        req.valid = true;
        req.requires_confirm = action_needs_confirm(req.action);
        return req;
    };

    // === 1. PERSISTENT MEMORY COMMANDS ===
    for (const char* p : { "remember that ", "remember ", "save to memory ", "save memory ", "don't forget ", "dont forget " }) {
        if (starts_with(clean, p)) {
            size_t off = std::strlen(p);
            std::string fact = clean.size() > off ? trim_copy(clean.substr(off)) : "";
            if (!fact.empty()) return set("remember", fact);
        }
    }
    if (clean == "what do you remember" || clean == "show memories" || clean == "my memories" ||
        clean == "list memories" || clean == "list memory" || clean == "show memory") {
        return set("list_memories");
    }
    if (clean == "clear memory" || clean == "clear memories" || clean == "forget everything") {
        return set("clear_memories");
    }
    for (const char* p : { "forget about ", "forget ", "delete memory " }) {
        if (starts_with(clean, p)) return set("forget", trim_copy(clean.substr(std::strlen(p))));
    }

    // === 2. BROWSER TAB & VIDEO CONTROLS ===
    if (clean == "close tab" || clean == "close this tab" || clean == "close the tab") {
        return set("close_tab", "", "", 1);
    }
    if (starts_with(clean, "close ") && (ends_with(clean, " tabs") || ends_with(clean, " tab"))) {
        std::string mid = trim_copy(clean.substr(6));
        int cnt = 1;
        try { cnt = std::clamp(std::stoi(mid), 1, 20); } catch (...) {}
        return set("close_tab", "", "", cnt);
    }
    if (clean == "reopen tab" || clean == "restore tab" || clean == "undo close tab") return set("hotkey", "ctrl+shift+t");
    if (clean == "new tab" || clean == "open new tab") return set("hotkey", "ctrl+t");
    if (clean == "next tab") return set("hotkey", "ctrl+tab");
    if (clean == "previous tab" || clean == "prev tab") return set("hotkey", "ctrl+shift+tab");
    if (clean == "refresh" || clean == "refresh page" || clean == "reload page" || clean == "reload") return set("hotkey", "f5");
    if (clean == "fullscreen" || clean == "full screen") return set("hotkey", "f11");
    if (clean == "scroll down") return set("hotkey", "pgdn");
    if (clean == "scroll up")   return set("hotkey", "pgup");
    if (clean == "pause video" || clean == "resume video") return set("hotkey", "space");

    // === 2.5 COMPOUND "open <folder> (folder) and play/open <file>" ===
    // Must run BEFORE single "open " / URL checks so filenames like "Sahiba(KoshalWorld.Com).mp3" NEVER open Chrome tabs!
    {
        size_t and_play = clean.find(" and play ");
        size_t and_open = (and_play == std::string::npos) ? clean.find(" and open ") : std::string::npos;
        size_t sep = (and_play != std::string::npos) ? and_play : and_open;
        if (sep != std::string::npos && (starts_with(clean, "open ") || starts_with(clean, "go to "))) {
            size_t head_off = starts_with(clean, "open ") ? 5 : 6;
            std::string folder = trim_copy(clean.substr(head_off, sep - head_off));
            if (ends_with(folder, " folder")) folder = trim_copy(folder.substr(0, folder.size() - 7));
            if (ends_with(folder, " directory")) folder = trim_copy(folder.substr(0, folder.size() - 10));
            std::string item = trim_copy(clean.substr(sep + 10));
            if (!folder.empty() && !item.empty() && !map_folder_name(folder).empty()) {
                return set("open_folder_and_play", folder, item);
            }
        }
    }

    // === 3. COMPOUND CHROME / YOUTUBE / PLAY VIDEO & MUSIC ===
    for (const char* p : {
        "start chrome and search for ", "start chrome and search ",
        "open chrome and search for ",  "open chrome and search ",
        "chrome and search for ",       "chrome and search ",
        "open browser and search for ", "open browser and search ",
        "open google and search for ",  "open google and search "
    }) {
        if (starts_with(clean, p)) return set("chrome_search", clean.substr(std::strlen(p)));
    }
    for (const char* p : {
        "start chrome and go to ", "start chrome and open ",
        "open chrome and go to ",  "open chrome and open "
    }) {
        if (starts_with(clean, p)) {
            std::string dest = trim_copy(clean.substr(std::strlen(p)));
            if (dest == "youtube") return set("chrome_url", "https://www.youtube.com");
            if (dest == "gmail")   return set("chrome_url", "https://mail.google.com");
            if (dest == "github")  return set("chrome_url", "https://github.com");
            if (dest == "whatsapp") return set("chrome_url", "https://web.whatsapp.com");
            if (dest == "instagram") return set("chrome_url", "https://www.instagram.com");
            if (dest == "subscriptions" || dest == "youtube subscriptions")
                return set("chrome_url", "https://www.youtube.com/feed/channels");
            if (starts_with(dest, "http://") || starts_with(dest, "https://"))
                return set("chrome_url", dest);
            if (contains(dest, ".com") || contains(dest, ".org") || contains(dest, ".net") || contains(dest, ".io"))
                return set("chrome_url", "https://" + dest);
            return set("chrome_search", dest);
        }
    }

    // Play video / music (local files first, or Chrome YouTube!)
    for (const char* p : {
        "play video in chrome ", "play in chrome ",
        "open youtube and search for ", "open youtube and search ",
        "start youtube and search ", "search youtube for ",
        "play on youtube "
    }) {
        if (starts_with(clean, p)) return set("youtube_search", clean.substr(std::strlen(p)));
    }
    if (starts_with(clean, "play ") && ends_with(clean, " in chrome")) {
        std::string q = trim_copy(clean.substr(5, clean.size() - 5 - 10));
        return set("youtube_search", q);
    }
    if (starts_with(clean, "play ") && ends_with(clean, " on youtube")) {
        std::string q = trim_copy(clean.substr(5, clean.size() - 5 - 11));
        return set("youtube_search", q);
    }
    for (const char* p : { "open video ", "play video ", "open movie ", "play movie " }) {
        if (starts_with(clean, p)) return set("play_video", trim_copy(clean.substr(std::strlen(p))));
    }
    for (const char* p : { "open music ", "play music ", "play song ", "open song " }) {
        if (starts_with(clean, p)) return set("play_music", trim_copy(clean.substr(std::strlen(p))));
    }
    if (starts_with(clean, "play ") && clean != "play" && clean != "play pause" && clean != "play music" && clean != "play video") {
        // e.g. "play believer" or "play lo-fi beats" -> local music/video or YouTube in Chrome!
        return set("play_media", trim_copy(clean.substr(5)));
    }

    // Unsubscribe
    if (contains(clean, "unsubscribe")) {
        std::string ch;
        for (const char* p : { "unsubscribe from ", "unsubscribe the channel ", "unsubscribe channel ", "unsubscribe " }) {
            if (starts_with(clean, p)) { ch = trim_copy(clean.substr(std::strlen(p))); break; }
        }
        if (ch == "that channel" || ch == "this channel" || ch == "channel") ch.clear();
        return set("youtube_unsubscribe", ch);
    }

    // Notepad + AI code / note
    for (const char* p : {
        "open notepad and write code for ",
        "open notepad and write a program for ",
        "open notepad and write a script for ",
        "open notepad and code ",
        "notepad write code for ",
        "write code in notepad for "
    }) {
        if (starts_with(clean, p)) return set("notepad_code_llm", trim_copy(clean.substr(std::strlen(p))));
    }
    for (const char* p : { "open notepad and write ", "open notepad and type " }) {
        if (starts_with(clean, p)) {
            std::string body = trim_copy(clean.substr(std::strlen(p)));
            if (starts_with(body, "code ") || starts_with(body, "a code") || starts_with(body, "python ") ||
                starts_with(body, "cpp ") || starts_with(body, "javascript ") || starts_with(body, "html ")) {
                return set("notepad_code_llm", body);
            }
            return set("open_notepad_write", ".txt", body);
        }
    }

    // === 4. CLOSE ANY APP / WINDOW CONTROLS ===
    if (clean == "maximize window" || clean == "maximize") return set("window_action", "maximize");
    if (clean == "minimize window" || clean == "minimize") return set("window_action", "minimize");
    if (clean == "restore window") return set("window_action", "restore");
    if (clean == "close window" || clean == "close active window") return set("window_action", "close");
    if (starts_with(clean, "close ")) {
        std::string target = trim_copy(clean.substr(6));
        if (!target.empty() && target != "window" && target != "tab") {
            return set("close_app", target);
        }
    }

    // === 5. KEYBOARD / TYPING / FILES / FOLDERS / CLIPBOARD ===
    if (starts_with(clean, "type ")) return set("type_text", clean.substr(5));
    if (starts_with(clean, "press ")) return set("hotkey", clean.substr(6));
    if (clean == "save file" || clean == "save") return set("hotkey", "ctrl+s");
    if (clean == "switch window" || clean == "alt tab") return set("hotkey", "alt+tab");
    if (starts_with(clean, "create folder ") || starts_with(clean, "make folder ")) {
        size_t off = starts_with(clean, "create folder ") ? 14 : 12;
        std::string name = trim_copy(clean.substr(off));
        size_t on_desk = name.find(" on desktop");
        if (on_desk != std::string::npos) name = trim_copy(name.substr(0, on_desk));
        return set("create_folder", name);
    }
    if (starts_with(clean, "open file ") || starts_with(clean, "find file ")) {
        return set("open_file", trim_copy(clean.substr(10)));
    }
    if (starts_with(clean, "open folder ")) {
        return set("open_folder", trim_copy(clean.substr(12)));
    }
    if (starts_with(clean, "list ")) {
        std::string f = trim_copy(clean.substr(5));
        if (f == "downloads" || f == "desktop" || f == "documents" || f == "pictures" || f == "videos" || f == "music")
            return set("list_files", f);
    }
    if (clean == "read clipboard" || clean == "what is on my clipboard") return set("clipboard_get");

    // === 6. SYSTEM, VOLUME, BRIGHTNESS, MEDIA ===
    if (starts_with(clean, "set brightness to ") || starts_with(clean, "brightness ")) {
        std::string num_str = starts_with(clean, "set brightness to ") ? clean.substr(18) : clean.substr(11);
        int pct = -1;
        try { pct = std::stoi(num_str); } catch (...) {}
        if (pct >= 0 && pct <= 100) return set("brightness_set", "", "", std::clamp(pct, 10, 100));
    }
    if (contains(clean, "what time") || clean == "time" || clean == "current time" || clean == "date" || contains(clean, "what is the date"))
        return set("time");
    if (clean == "system info" || clean == "sysinfo" || contains(clean, "ram usage") ||
        contains(clean, "battery status") || contains(clean, "how much ram") || contains(clean, "system status"))
        return set("system_info");
    if (contains(clean, "screenshot") || contains(clean, "screen shot") || contains(clean, "capture screen"))
        return set("screenshot");
    if (clean == "lock" || clean == "lock pc" || clean == "lock screen" || clean == "lock computer")
        return set("lock_screen");
    if (clean == "show desktop" || clean == "minimize all" || clean == "minimize everything")
        return set("show_desktop");
    if (clean == "sleep" || clean == "sleep pc" || clean == "put pc to sleep") return set("sleep");
    if (clean == "shutdown" || clean == "shut down" || clean == "shutdown pc" || clean == "turn off pc") return set("shutdown");
    if (clean == "restart" || clean == "restart pc" || clean == "reboot") return set("restart");
    if (clean == "mute" || clean == "mute audio" || clean == "mute volume" || clean == "silence") return set("mute");
    if (clean == "unmute" || clean == "unmute audio" || clean == "unmute volume") return set("unmute");
    if (contains(clean, "volume up") || clean == "louder" || clean == "increase volume" || clean == "turn up volume") return set("volume_up");
    if (contains(clean, "volume down") || clean == "quieter" || clean == "decrease volume" || clean == "lower volume") return set("volume_down");
    if (starts_with(clean, "set volume to ") || starts_with(clean, "volume ")) {
        std::string num_str = starts_with(clean, "set volume to ") ? clean.substr(14) : clean.substr(7);
        int pct = -1;
        try { pct = std::stoi(num_str); } catch (...) {}
        if (pct >= 0 && pct <= 100) return set("volume_set", "", "", pct);
    }
    if (clean == "play" || clean == "pause" || clean == "play pause" || clean == "resume music" || clean == "pause music") return set("media_play_pause");
    if (clean == "next track" || clean == "next song" || clean == "skip song" || clean == "skip") return set("media_next");
    if (clean == "previous track" || clean == "previous song" || clean == "prev song") return set("media_prev");
    if (starts_with(clean, "search google for ") || starts_with(clean, "google ")) {
        size_t off = starts_with(clean, "search google for ") ? 18 : 7;
        return set("search_web", clean.substr(off));
    }
    if (starts_with(clean, "search for ")) return set("search_web", clean.substr(11));

    // === 7. OPEN ANY APP, WEBSITE, FOLDER, OR LOCAL MEDIA FILE ===
    if (starts_with(clean, "open ") || starts_with(clean, "start ") || starts_with(clean, "launch ")) {
        size_t off = starts_with(clean, "open ") ? 5 : (starts_with(clean, "start ") ? 6 : 7);
        std::string target = trim_copy(clean.substr(off));
        std::string target_no_folder = target;
        if (ends_with(target_no_folder, " folder")) target_no_folder = trim_copy(target_no_folder.substr(0, target_no_folder.size() - 7));

        if (!map_folder_name(target_no_folder).empty()) {
            return set("open_folder", target_no_folder);
        }
        // Check local file/media extensions BEFORE web URL check (handles e.g. "Sahiba(KoshalWorld.Com).mp3"!)
        if (has_local_media_ext(target)) {
            return set("play_media", target);
        }
        if (has_local_file_ext(target)) {
            return set("open_file", target);
        }
        if (looks_like_web_url(target)) {
            std::string url = starts_with(target, "http") ? target : ("https://" + target);
            return set("chrome_url", url);
        }
        if (target == "youtube")   return set("chrome_url", "https://www.youtube.com");
        if (target == "google")    return set("chrome_url", "https://www.google.com");
        if (target == "github")    return set("chrome_url", "https://github.com");
        if (target == "gmail")     return set("chrome_url", "https://mail.google.com");
        if (target == "whatsapp")  return set("chrome_url", "https://web.whatsapp.com");
        if (target == "instagram") return set("chrome_url", "https://www.instagram.com");
        if (target == "reddit")    return set("chrome_url", "https://www.reddit.com");
        if (target == "netflix")   return set("chrome_url", "https://www.netflix.com");
        if (target == "chatgpt")   return set("chrome_url", "https://chatgpt.com");
        return set("open_app", target);
    }

    return req;
}

std::vector<ActionRequest> parse_actions_from_llm(std::string_view llm_text) {
    std::vector<ActionRequest> list;
    auto find_json_obj = [&](std::string_view marker) -> std::string_view {
        size_t start = llm_text.find(marker);
        if (start == std::string_view::npos) return {};
        int depth = 0; bool in_str = false, esc = false;
        for (size_t i = start; i < llm_text.size(); ++i) {
            char c = llm_text[i];
            if (in_str) {
                if (esc) esc = false;
                else if (c == '\\') esc = true;
                else if (c == '"') in_str = false;
            } else {
                if (c == '"') in_str = true;
                else if (c == '{') ++depth;
                else if (c == '}') { if (--depth == 0) return llm_text.substr(start, i + 1 - start); }
            }
        }
        return {};
    };

    std::string_view steps_sv = find_json_obj("{\"steps\"");
    if (steps_sv.empty()) steps_sv = find_json_obj("{ \"steps\"");
    if (!steps_sv.empty()) {
        json::Value root;
        if (json::parse(steps_sv, root) && root.is_object()) {
            if (auto* arr = root.get("steps"); arr && arr->is_array()) {
                for (const auto& elem : arr->arr_val) {
                    auto r = parse_single_obj(elem);
                    if (r.valid) list.push_back(std::move(r));
                }
                if (!list.empty()) return list;
            }
        }
    }
    std::string_view single_sv = find_json_obj("{\"action\"");
    if (single_sv.empty()) single_sv = find_json_obj("{ \"action\"");
    if (!single_sv.empty()) {
        json::Value root;
        if (json::parse(single_sv, root) && root.is_object()) {
            auto r = parse_single_obj(root);
            if (r.valid) list.push_back(std::move(r));
        }
    }
    return list;
}

ActionRequest parse_action_from_llm(std::string_view llm_text) {
    auto list = parse_actions_from_llm(llm_text);
    return list.empty() ? ActionRequest{} : list.front();
}

ActionResult execute_action(const ActionRequest& req, HWND parent_hwnd) {
    ActionResult res;
    if (!req.valid) { res.summary = "No action to execute."; return res; }
    const std::string& a = req.action;

    if (req.requires_confirm) {
        std::wstring prompt = L"Siku wants to perform this PC operation:\n\nAction: " +
                              utf8_to_wide(a) + L"\nTarget: " + utf8_to_wide(req.target) +
                              L"\n\nAllow this action?";
        int choice = MessageBoxW(parent_hwnd, prompt.c_str(), L"Siku — Confirm PC Action",
                                 MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
        if (choice != IDYES) { res.cancelled = true; res.summary = "Cancelled " + a + "."; return res; }
    }

    if (a == "close_tab") {
        HWND chrome = find_window_by_exe("chrome.exe");
        if (!chrome) chrome = find_window_by_exe("msedge.exe");
        if (chrome) { SetForegroundWindow(chrome); Sleep(90); }
        int cnt = std::clamp(req.value > 0 ? req.value : 1, 1, 20);
        res.ok = send_hotkey_combo("ctrl+w", cnt);
        res.summary = res.ok ? ("Closed " + std::to_string(cnt) + " tab" + (cnt > 1 ? "s." : ".")) : "Could not close tab.";
        return res;
    }
    if (a == "close_app") {
        res.ok = close_app_by_name(req.target, parent_hwnd, res.summary);
        return res;
    }
    if (a == "chrome_search") {
        std::string url = "https://www.google.com/search?q=" + url_encode(req.target);
        res.ok = launch_browser_url(parent_hwnd, "chrome.exe", url);
        res.summary = res.ok ? ("Opened Chrome and searched for " + req.target + ".") : "Could not launch Chrome.";
        return res;
    }
    if (a == "chrome_url") {
        std::string url = req.target;
        if (!starts_with(url, "http://") && !starts_with(url, "https://")) url = "https://" + url;
        res.ok = launch_browser_url(parent_hwnd, "chrome.exe", url);
        res.summary = res.ok ? ("Opened " + url + " in Chrome.") : "Could not open URL in Chrome.";
        return res;
    }
    if (a == "youtube_search" || a == "search_youtube") {
        std::string url = "https://www.youtube.com/results?search_query=" + url_encode(req.target);
        res.ok = launch_browser_url(parent_hwnd, "chrome.exe", url);
        res.summary = res.ok ? ("Opened YouTube in Chrome for " + req.target + ".") : "Could not open YouTube.";
        return res;
    }
    if (a == "open_folder_and_play") {
        std::wstring folder_path = map_folder_name(req.target);
        if (folder_path.empty()) folder_path = utf8_to_wide(req.target);

        // Search inside that folder first, then standard media folders
        std::string q = to_lower_ascii(trim_copy(req.content));
        std::wstring hit = find_file_recursive(folder_path, q, nullptr, 0, false, 2);
        if (hit.empty()) {
            std::wstring fallbacks[] = {
                get_known_folder(FOLDERID_Downloads), get_known_folder(FOLDERID_Music),
                get_known_folder(FOLDERID_Videos), get_known_folder(FOLDERID_Desktop)
            };
            for (const auto& fb : fallbacks) {
                hit = find_file_recursive(fb, q, nullptr, 0, false, 2);
                if (!hit.empty()) break;
            }
        }
        if (!hit.empty()) {
            // Open Explorer highlighting the exact file, wait briefly, then launch player so it stays on top & auto-plays!
            std::wstring sel_arg = L"/select,\"" + hit + L"\"";
            ShellExecuteW(parent_hwnd, L"open", L"explorer.exe", sel_arg.c_str(), nullptr, SW_SHOWNORMAL);
            Sleep(180);
            res.ok = launch_media_file(parent_hwnd, hit);
            res.summary = res.ok ? ("Opened folder and playing: " + wide_to_utf8(hit)) : ("Opened folder, but could not play: " + req.content);
            return res;
        }
        ShellExecuteW(parent_hwnd, L"open", folder_path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        res.summary = "Opened " + req.target + " folder, but could not find file: " + req.content;
        return res;
    }
    if (a == "play_video") {
        static const char* kVids[] = { ".mp4", ".mkv", ".webm", ".avi", ".mov", ".wmv" };
        std::string q = to_lower_ascii(req.target);
        std::wstring hit = find_file_recursive(get_known_folder(FOLDERID_Videos), q, kVids, std::size(kVids), false, 2);
        if (hit.empty()) hit = find_file_recursive(get_known_folder(FOLDERID_Downloads), q, kVids, std::size(kVids), false, 2);
        if (!hit.empty()) {
            res.ok = launch_media_file(parent_hwnd, hit);
            res.summary = res.ok ? ("Playing video: " + wide_to_utf8(hit)) : "Could not play video.";
            return res;
        }
        if (has_local_media_ext(q)) {
            res.summary = "Could not find local video file: " + req.target;
            return res;
        }
        // Fallback: open YouTube search in Chrome!
        std::string url = "https://www.youtube.com/results?search_query=" + url_encode(req.target);
        res.ok = launch_browser_url(parent_hwnd, "chrome.exe", url);
        res.summary = res.ok ? ("No local video found — opened YouTube in Chrome for " + req.target + ".") : "Could not find video.";
        return res;
    }
    if (a == "play_music" || a == "play_media") {
        static const char* kAud[] = { ".mp3", ".wav", ".flac", ".m4a", ".ogg", ".wma", ".aac" };
        static const char* kVid[] = { ".mp4", ".mkv", ".webm", ".avi", ".mov" };
        std::string q = to_lower_ascii(req.target);
        std::wstring hit = find_file_recursive(get_known_folder(FOLDERID_Downloads), q, nullptr, 0, false, 2);
        if (hit.empty()) hit = find_file_recursive(get_known_folder(FOLDERID_Music), q, kAud, std::size(kAud), false, 2);
        if (hit.empty() && a == "play_media") hit = find_file_recursive(get_known_folder(FOLDERID_Videos), q, kVid, std::size(kVid), false, 2);
        if (hit.empty()) hit = find_file_recursive(get_known_folder(FOLDERID_Desktop), q, kAud, std::size(kAud), false, 2);
        if (!hit.empty()) {
            res.ok = launch_media_file(parent_hwnd, hit);
            res.summary = res.ok ? ("Playing: " + wide_to_utf8(hit)) : "Could not play media file.";
            return res;
        }
        if (has_local_media_ext(q)) {
            res.summary = "Could not find local file: " + req.target;
            return res;
        }
        std::string url = "https://www.youtube.com/results?search_query=" + url_encode(req.target);
        res.ok = launch_browser_url(parent_hwnd, "chrome.exe", url);
        res.summary = res.ok ? ("Playing search on YouTube in Chrome for " + req.target + ".") : "Could not open YouTube.";
        return res;
    }
    if (a == "youtube_unsubscribe") {
        std::string url = req.target.empty()
            ? "https://www.youtube.com/feed/channels"
            : ("https://www.youtube.com/results?search_query=" + url_encode(req.target + " channel"));
        res.ok = launch_browser_url(parent_hwnd, "chrome.exe", url);
        res.summary = res.ok
            ? (req.target.empty()
                ? "Opened your YouTube subscriptions in Chrome. Click Subscribed next to the channel to confirm unsubscribe."
                : ("Opened " + req.target + " on YouTube in Chrome. Click Subscribed to confirm unsubscribe."))
            : "Could not open YouTube in Chrome.";
        return res;
    }
    if (a == "open_app") {
        std::wstring cmd = map_app_alias(req.target);
        if (!cmd.empty()) {
            HINSTANCE r = ShellExecuteW(parent_hwnd, L"open", cmd.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            if (reinterpret_cast<INT_PTR>(r) > 32) {
                res.ok = true;
                res.summary = "Opened " + req.target + ".";
                return res;
            }
        }
        // Fallback: search ALL Start Menu & Desktop shortcuts so Siku can launch ANY installed app!
        std::wstring lnk = find_start_menu_app(req.target);
        if (!lnk.empty()) {
            HINSTANCE r = ShellExecuteW(parent_hwnd, L"open", lnk.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            res.ok = reinterpret_cast<INT_PTR>(r) > 32;
            res.summary = res.ok ? ("Opened " + req.target + ".") : ("Could not launch " + req.target + ".");
            return res;
        }
        // Final direct attempt
        HINSTANCE r = ShellExecuteW(parent_hwnd, L"open", utf8_to_wide(req.target).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        res.ok = reinterpret_cast<INT_PTR>(r) > 32;
        res.summary = res.ok ? ("Opened " + req.target + ".") : ("Could not find app: " + req.target + ".");
        return res;
    }
    if (a == "open_folder") {
        std::wstring path = map_folder_name(req.target);
        if (path.empty()) {
            std::string q = to_lower_ascii(req.target);
            std::wstring roots[] = { get_known_folder(FOLDERID_Desktop), get_known_folder(FOLDERID_Documents),
                                     get_known_folder(FOLDERID_Downloads), L"D:\\" };
            for (const auto& rt : roots) {
                path = find_file_recursive(rt, q, nullptr, 0, true, 1);
                if (!path.empty()) break;
            }
        }
        if (path.empty()) path = utf8_to_wide(req.target);
        HINSTANCE r = ShellExecuteW(parent_hwnd, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        res.ok = reinterpret_cast<INT_PTR>(r) > 32;
        res.summary = res.ok ? ("Opened folder: " + wide_to_utf8(path)) : ("Could not find folder: " + req.target + ".");
        return res;
    }
    if (a == "open_file") {
        std::string q = to_lower_ascii(req.target);
        std::wstring roots[] = { get_known_folder(FOLDERID_Desktop), get_known_folder(FOLDERID_Documents),
                                 get_known_folder(FOLDERID_Downloads), get_known_folder(FOLDERID_Videos),
                                 get_known_folder(FOLDERID_Music) };
        std::wstring hit;
        for (const auto& rt : roots) {
            hit = find_file_recursive(rt, q, nullptr, 0, false, 2);
            if (!hit.empty()) break;
        }
        if (!hit.empty()) {
            HINSTANCE r = ShellExecuteW(parent_hwnd, L"open", hit.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            res.ok = reinterpret_cast<INT_PTR>(r) > 32;
            res.summary = res.ok ? ("Opened " + wide_to_utf8(hit)) : "Could not open file.";
            return res;
        }
        res.summary = "Could not find file matching: " + req.target;
        return res;
    }
    if (a == "open_notepad_write") {
        std::wstring path;
        res.ok = open_notepad_with_text(parent_hwnd, req.content, req.target.empty() ? ".txt" : req.target, path);
        res.summary = res.ok ? ("Opened Notepad with " + wide_to_utf8(path)) : "Failed to open Notepad.";
        return res;
    }
    if (a == "create_folder") {
        std::wstring name = utf8_to_wide(req.target.empty() ? "NewFolder" : req.target);
        std::wstring full = (name.find(L':') != std::wstring::npos) ? name : (get_known_folder(FOLDERID_Desktop) + L"\\" + name);
        res.ok = CreateDirectoryW(full.c_str(), nullptr) != FALSE || GetLastError() == ERROR_ALREADY_EXISTS;
        res.summary = res.ok ? ("Created folder " + wide_to_utf8(full)) : "Failed to create folder.";
        return res;
    }
    if (a == "list_files") {
        std::wstring path = map_folder_name(req.target);
        res.ok = true;
        res.summary = path.empty() ? "Unknown folder." : list_folder_brief(path);
        return res;
    }
    if (a == "open_url") {
        std::string url = req.target;
        if (!starts_with(url, "http://") && !starts_with(url, "https://")) { res.summary = "Blocked non-HTTP URL."; return res; }
        res.ok = launch_browser_url(parent_hwnd, "", url);
        res.summary = res.ok ? ("Opened " + url + ".") : "Could not open URL.";
        return res;
    }
    if (a == "search_web") {
        std::string url = "https://www.google.com/search?q=" + url_encode(req.target);
        res.ok = launch_browser_url(parent_hwnd, "", url);
        res.summary = res.ok ? ("Searching Google for " + req.target + ".") : "Could not open browser.";
        return res;
    }
    if (a == "type_text") { send_unicode_text(req.target); res.ok = true; res.summary = "Typed text into active window."; return res; }
    if (a == "hotkey") {
        res.ok = send_hotkey_combo(req.target, req.value > 0 ? req.value : 1);
        res.summary = res.ok ? ("Pressed " + req.target + ".") : ("Unknown hotkey: " + req.target);
        return res;
    }
    if (a == "window_action") {
        HWND fg = GetForegroundWindow();
        if (req.target == "show_desktop") { send_hotkey_combo("win+d"); res.ok = true; res.summary = "Showing desktop."; return res; }
        if (fg && fg != parent_hwnd) {
            if (req.target == "maximize") { ShowWindow(fg, SW_MAXIMIZE); res.ok = true; res.summary = "Maximized window."; }
            else if (req.target == "minimize") { ShowWindow(fg, SW_MINIMIZE); res.ok = true; res.summary = "Minimized window."; }
            else if (req.target == "restore") { ShowWindow(fg, SW_RESTORE); res.ok = true; res.summary = "Restored window."; }
            else if (req.target == "close") { PostMessageW(fg, WM_CLOSE, 0, 0); res.ok = true; res.summary = "Closed active window."; }
        } else res.summary = "No external active window to control.";
        return res;
    }
    if (a == "volume_up") { tap_vk(VK_VOLUME_UP, 5); res.ok = true; res.summary = "Turned volume up."; return res; }
    if (a == "volume_down") { tap_vk(VK_VOLUME_DOWN, 5); res.ok = true; res.summary = "Turned volume down."; return res; }
    if (a == "mute") { res.ok = set_master_mute(true); if (!res.ok) { tap_vk(VK_VOLUME_MUTE, 1); res.ok = true; } res.summary = "Audio muted."; return res; }
    if (a == "unmute") { res.ok = set_master_mute(false); if (!res.ok) { tap_vk(VK_VOLUME_MUTE, 1); res.ok = true; } res.summary = "Audio unmuted."; return res; }
    if (a == "volume_set") {
        res.ok = set_master_volume_percent(req.value >= 0 ? req.value : 50);
        res.summary = res.ok ? ("Set volume to " + std::to_string(std::clamp(req.value, 0, 100)) + " percent.") : "Failed to set volume.";
        return res;
    }
    if (a == "brightness_set") {
        int pct = std::clamp(req.value >= 0 ? req.value : 70, 10, 100);
        std::wstring cmd = L"-NoProfile -WindowStyle Hidden -Command \"(Get-WmiObject -Namespace root/WMI -Class WmiMonitorBrightnessMethods).WmiSetBrightness(1," + std::to_wstring(pct) + L")\"";
        HINSTANCE r = ShellExecuteW(parent_hwnd, L"open", L"powershell.exe", cmd.c_str(), nullptr, SW_HIDE);
        res.ok = reinterpret_cast<INT_PTR>(r) > 32;
        res.summary = res.ok ? ("Set brightness to " + std::to_string(pct) + " percent.") : "Could not adjust brightness.";
        return res;
    }
    if (a == "media_play_pause") { tap_vk(VK_MEDIA_PLAY_PAUSE); res.ok = true; res.summary = "Toggled media playback."; return res; }
    if (a == "media_next") { tap_vk(VK_MEDIA_NEXT_TRACK); res.ok = true; res.summary = "Skipped to next track."; return res; }
    if (a == "media_prev") { tap_vk(VK_MEDIA_PREV_TRACK); res.ok = true; res.summary = "Went to previous track."; return res; }
    if (a == "screenshot") {
        std::wstring path;
        res.ok = save_screenshot_png(path);
        res.summary = res.ok ? ("Screenshot saved to " + wide_to_utf8(path)) : "Failed to save screenshot.";
        return res;
    }
    if (a == "lock_screen") { res.ok = LockWorkStation() != FALSE; res.summary = res.ok ? "Locking screen." : "Could not lock screen."; return res; }
    if (a == "show_desktop") { send_hotkey_combo("win+d"); res.ok = true; res.summary = "Showing desktop."; return res; }
    if (a == "system_info") { res.ok = true; res.summary = gather_system_info(); return res; }
    if (a == "time") { res.ok = true; res.summary = current_time_string(); return res; }
    if (a == "clipboard_get") {
        std::string txt = get_clipboard_utf8(parent_hwnd);
        res.ok = true; res.summary = txt.empty() ? "Clipboard is empty." : ("Clipboard contains: " + txt.substr(0, 300));
        return res;
    }
    if (a == "clipboard_set") {
        res.ok = set_clipboard_utf8(parent_hwnd, req.content.empty() ? req.target : req.content);
        res.summary = res.ok ? "Copied to clipboard." : "Failed to update clipboard.";
        return res;
    }
    if (a == "write_file") {
        std::wstring fname = utf8_to_wide(req.target.empty() ? "siku_note.txt" : req.target);
        std::wstring full_path = (fname.find(L':') != std::wstring::npos) ? fname : (get_known_folder(FOLDERID_Desktop) + L"\\" + fname);
        HANDLE hf = CreateFileW(full_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hf == INVALID_HANDLE_VALUE) { res.summary = "Could not write file."; return res; }
        DWORD written = 0;
        WriteFile(hf, req.content.data(), static_cast<DWORD>(req.content.size()), &written, nullptr);
        CloseHandle(hf);
        res.ok = true; res.summary = "Saved note to " + wide_to_utf8(full_path);
        return res;
    }
    if (a == "run_command") {
        std::wstring args = L"-NoProfile -ExecutionPolicy Bypass -Command \"" + utf8_to_wide(req.target) + L"\"";
        HINSTANCE r = ShellExecuteW(parent_hwnd, L"open", L"powershell.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
        res.ok = reinterpret_cast<INT_PTR>(r) > 32;
        res.summary = res.ok ? ("Launched command: " + req.target) : "Failed to run command.";
        return res;
    }
    if (a == "sleep") {
        HINSTANCE r = ShellExecuteW(parent_hwnd, L"open", L"rundll32.exe", L"powrprof.dll,SetSuspendState 0,1,0", nullptr, SW_HIDE);
        res.ok = reinterpret_cast<INT_PTR>(r) > 32;
        res.summary = res.ok ? "Putting PC to sleep." : "Could not sleep PC.";
        return res;
    }
    if (a == "shutdown") {
        HINSTANCE r = ShellExecuteW(parent_hwnd, L"open", L"shutdown.exe", L"/s /t 10", nullptr, SW_HIDE);
        res.ok = reinterpret_cast<INT_PTR>(r) > 32;
        res.summary = res.ok ? "Shutting down in 10 seconds." : "Failed to initiate shutdown.";
        return res;
    }
    if (a == "restart") {
        HINSTANCE r = ShellExecuteW(parent_hwnd, L"open", L"shutdown.exe", L"/r /t 10", nullptr, SW_HIDE);
        res.ok = reinterpret_cast<INT_PTR>(r) > 32;
        res.summary = res.ok ? "Restarting in 10 seconds." : "Failed to initiate restart.";
        return res;
    }

    res.summary = "Unknown PC action: " + a;
    return res;
}

} // namespace zephyr::actions
