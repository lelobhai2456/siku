#include "voice/voice_engine.h"
#include "json/json.h"
#include "app/utf.h"
#include <objbase.h>
#include <sapi.h>
#include <mmsystem.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <vector>

namespace zephyr::voice {

namespace {

std::wstring get_exe_dir() {
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring dir(exe);
    size_t pos = dir.find_last_of(L"\\/");
    if (pos != std::wstring::npos) dir.resize(pos);
    return dir;
}

std::wstring find_whisper_script() {
    std::wstring dir = get_exe_dir();
    std::wstring candidates[] = {
        dir + L"\\tools\\whisper_stt.py",
        dir + L"\\..\\tools\\whisper_stt.py",
        L"D:\\idk\\tools\\whisper_stt.py"
    };
    for (const auto& c : candidates) {
        if (GetFileAttributesW(c.c_str()) != INVALID_FILE_ATTRIBUTES) return c;
    }
    return {};
}

std::wstring find_hindi_phrases_json() {
    std::wstring dir = get_exe_dir();
    std::wstring candidates[] = {
        dir + L"\\assets\\hindi_phrases.json",
        dir + L"\\..\\assets\\hindi_phrases.json",
        L"D:\\idk\\assets\\hindi_phrases.json"
    };
    for (const auto& c : candidates) {
        if (GetFileAttributesW(c.c_str()) != INVALID_FILE_ATTRIBUTES) return c;
    }
    return {};
}

std::wstring find_hindi_audio_dir() {
    std::wstring dir = get_exe_dir();
    std::wstring candidates[] = {
        dir + L"\\voices\\siku_hindi",
        dir + L"\\local_ai\\voices\\siku_hindi",
        dir + L"\\..\\local_ai\\voices\\siku_hindi",
        L"D:\\idk\\local_ai\\voices\\siku_hindi"
    };
    for (const auto& c : candidates) {
        DWORD attr = GetFileAttributesW(c.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) return c;
    }
    return {};
}

bool read_utf8_file(const std::wstring& path, std::string& out) {
    out.clear();
    HANDLE hf = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return false;
    DWORD sz = GetFileSize(hf, nullptr);
    if (sz == INVALID_FILE_SIZE || sz == 0 || sz > 4 * 1024 * 1024) {
        CloseHandle(hf);
        return false;
    }
    out.resize(sz);
    DWORD rd = 0;
    BOOL ok = ReadFile(hf, out.data(), sz, &rd, nullptr);
    CloseHandle(hf);
    if (!ok) return false;
    out.resize(rd);
    return true;
}

// Pick the real hardware microphone (skip Stereo Mix & VB-Audio Virtual Cable!)
UINT choose_wavein_device() {
    UINT count = waveInGetNumDevs();
    UINT best_id = WAVE_MAPPER;
    int best_rank = 999;
    for (UINT i = 0; i < count; ++i) {
        WAVEINCAPSW caps{};
        if (waveInGetDevCapsW(i, &caps, sizeof(caps)) != MMSYSERR_NOERROR) continue;
        std::string nm = to_lower_ascii(wide_to_utf8(caps.szPname));
        int rank = 50;
        if (nm.find("stereo mix") != std::string::npos || nm.find("cable output") != std::string::npos || nm.find("vb-audio") != std::string::npos) {
            rank = 900;
        } else if (nm.find("microphone array") != std::string::npos || nm.find("microphone") != std::string::npos) {
            rank = 0;
        } else if (nm.find("headset") != std::string::npos || nm.find("mic") != std::string::npos) {
            rank = 5;
        }
        if (rank < best_rank) {
            best_rank = rank;
            best_id = i;
        }
    }
    return best_id;
}

bool write_pcm16_wav(const std::wstring& path, const std::vector<int16_t>& samples, uint32_t sample_rate) {
    HANDLE hf = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return false;

    uint32_t data_bytes = static_cast<uint32_t>(samples.size() * sizeof(int16_t));
    uint32_t riff_size = 36 + data_bytes;
    uint16_t audio_fmt = 1; // PCM
    uint16_t channels = 1;
    uint16_t bits = 16;
    uint32_t byte_rate = sample_rate * channels * (bits / 8);
    uint16_t block_align = channels * (bits / 8);
    uint32_t fmt_size = 16;

    DWORD w = 0;
    WriteFile(hf, "RIFF", 4, &w, nullptr);
    WriteFile(hf, &riff_size, 4, &w, nullptr);
    WriteFile(hf, "WAVE", 4, &w, nullptr);
    WriteFile(hf, "fmt ", 4, &w, nullptr);
    WriteFile(hf, &fmt_size, 4, &w, nullptr);
    WriteFile(hf, &audio_fmt, 2, &w, nullptr);
    WriteFile(hf, &channels, 2, &w, nullptr);
    WriteFile(hf, &sample_rate, 4, &w, nullptr);
    WriteFile(hf, &byte_rate, 4, &w, nullptr);
    WriteFile(hf, &block_align, 2, &w, nullptr);
    WriteFile(hf, &bits, 2, &w, nullptr);
    WriteFile(hf, "data", 4, &w, nullptr);
    WriteFile(hf, &data_bytes, 4, &w, nullptr);
    if (data_bytes > 0) WriteFile(hf, samples.data(), data_bytes, &w, nullptr);
    CloseHandle(hf);
    return true;
}

double compute_rms(const int16_t* data, size_t count) {
    if (count == 0) return 0.0;
    double sum = 0.0;
    for (size_t i = 0; i < count; ++i) {
        double v = static_cast<double>(data[i]);
        sum += v * v;
    }
    return std::sqrt(sum / static_cast<double>(count));
}

bool read_pipe_line(HANDLE hPipe, std::string& line_out, DWORD timeout_ms) {
    line_out.clear();
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        DWORD avail = 0;
        if (!PeekNamedPipe(hPipe, nullptr, 0, nullptr, &avail, nullptr)) return false;
        if (avail == 0) {
            Sleep(25);
            continue;
        }
        char ch = 0;
        DWORD read = 0;
        if (!ReadFile(hPipe, &ch, 1, &read, nullptr) || read == 0) return false;
        if (ch == '\n') return true;
        if (ch != '\r') line_out.push_back(ch);
        if (line_out.size() > 65536) return true;
    }
    return false;
}

ISpVoice* create_sapi_voice_with_pref(bool prefer_hindi) {
    ISpVoice* v = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_ALL, IID_ISpVoice, reinterpret_cast<void**>(&v));
    if (FAILED(hr) || !v) return nullptr;

    ISpObjectTokenCategory* cat = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_SpObjectTokenCategory, nullptr, CLSCTX_ALL,
                                   IID_ISpObjectTokenCategory, reinterpret_cast<void**>(&cat))) && cat) {
        if (SUCCEEDED(cat->SetId(SPCAT_VOICES, FALSE))) {
            IEnumSpObjectTokens* en = nullptr;
            if (SUCCEEDED(cat->EnumTokens(nullptr, nullptr, &en)) && en) {
                ULONG count = 0;
                en->GetCount(&count);
                ISpObjectToken* best = nullptr;
                int best_rank = 999;
                for (ULONG i = 0; i < count; ++i) {
                    ISpObjectToken* tok = nullptr;
                    if (en->Next(1, &tok, nullptr) != S_OK || !tok) break;
                    wchar_t* desc = nullptr;
                    int rank = 999;
                    if (SUCCEEDED(tok->GetStringValue(nullptr, &desc)) && desc) {
                        std::wstring name(desc);
                        CoTaskMemFree(desc);
                        bool is_online = (name.find(L"Online") != std::wstring::npos);
                        if (prefer_hindi) {
                            if (name.find(L"Swara") != std::wstring::npos)             rank = 0;
                            else if (name.find(L"Kalpana") != std::wstring::npos)      rank = 1;
                            else if (name.find(L"AvaMultilingual") != std::wstring::npos) rank = 2;
                            else if (name.find(L"EmmaMultilingual") != std::wstring::npos) rank = 3;
                            else if (name.find(L"Madhur") != std::wstring::npos)       rank = 4;
                            else if (name.find(L"Hemant") != std::wstring::npos)       rank = 5;
                            else if (name.find(L"Sonia") != std::wstring::npos)        rank = 10;
                        } else {
                            if (name.find(L"Microsoft Sonia") != std::wstring::npos && !is_online) rank = 0;
                            else if (name.find(L"Sonia") != std::wstring::npos && !is_online)      rank = 1;
                            else if (name.find(L"Microsoft Aria") != std::wstring::npos && !is_online) rank = 2;
                            else if (name.find(L"Microsoft Ava") != std::wstring::npos && !is_online)  rank = 3;
                            else if (name.find(L"Sonia") != std::wstring::npos)                    rank = 4;
                            else if (name.find(L"Zira") != std::wstring::npos)                     rank = 5;
                        }
                    }
                    if (rank < best_rank) { if (best) best->Release(); best = tok; best_rank = rank; }
                    else tok->Release();
                }
                if (best) { v->SetVoice(best); best->Release(); }
                en->Release();
            }
        }
        cat->Release();
    }
    v->SetRate(0);
    return v;
}

} // namespace

bool contains_devanagari(std::string_view utf8) {
    size_t i = 0;
    while (i < utf8.size()) {
        unsigned char c = static_cast<unsigned char>(utf8[i]);
        if (c < 0x80) { ++i; continue; }
        // Devanagari block U+0900..U+097F encodes in UTF-8 as E0 A4 80 .. E0 A5 BF
        if (c == 0xE0 && i + 2 < utf8.size()) {
            unsigned char b1 = static_cast<unsigned char>(utf8[i + 1]);
            unsigned char b2 = static_cast<unsigned char>(utf8[i + 2]);
            if ((b1 == 0xA4 || b1 == 0xA5) && b2 >= 0x80 && b2 <= 0xBF) return true;
        }
        if ((c & 0xE0) == 0xC0) i += 2;
        else if ((c & 0xF0) == 0xE0) i += 3;
        else if ((c & 0xF8) == 0xF0) i += 4;
        else ++i;
    }
    return false;
}

std::string normalize_match_text(std::string_view utf8) {
    std::string out;
    out.reserve(utf8.size());
    bool prev_space = true;
    size_t i = 0;
    while (i < utf8.size()) {
        unsigned char c = static_cast<unsigned char>(utf8[i]);
        // Strip Devanagari danda (। U+0964 = E0 A5 A4) and double danda (॥ U+0965 = E0 A5 A5)
        if (c == 0xE0 && i + 2 < utf8.size() &&
            static_cast<unsigned char>(utf8[i + 1]) == 0xA5 &&
            (static_cast<unsigned char>(utf8[i + 2]) == 0xA4 || static_cast<unsigned char>(utf8[i + 2]) == 0xA5)) {
            i += 3;
            continue;
        }
        if (c < 0x80) {
            if (std::isalnum(c)) {
                out.push_back(static_cast<char>(std::tolower(c)));
                prev_space = false;
            } else if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '-' || c == '_') {
                if (!prev_space) { out.push_back(' '); prev_space = true; }
            }
            // Drop ASCII punctuation (.,!?'"():;*)
            ++i;
        } else {
            out.push_back(utf8[i++]);
            prev_space = false;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

bool load_hindi_phrases_json(const std::wstring& json_path, std::vector<HindiPhraseEntry>& out) {
    out.clear();
    std::string text;
    if (!read_utf8_file(json_path, text)) return false;

    json::Value root;
    if (!json::parse(text, root) || !root.is_object()) return false;
    auto* arr = root.get("phrases");
    if (!arr || !arr->is_array()) return false;

    out.reserve(arr->arr_val.size());
    for (const auto& item : arr->arr_val) {
        if (!item.is_object()) continue;
        HindiPhraseEntry e;
        e.id = item.at_path({"id"}).as_string();
        e.file = item.at_path({"file"}).as_string();
        e.hi = item.at_path({"hi"}).as_string();
        e.roman = item.at_path({"roman"}).as_string();
        if (auto* tr = item.get("triggers"); tr && tr->is_array()) {
            for (const auto& t : tr->arr_val) {
                if (t.is_string() && !t.str_val.empty()) e.triggers.push_back(t.str_val);
            }
        }
        if (!e.file.empty()) out.push_back(std::move(e));
    }
    return !out.empty();
}

std::string match_hindi_phrase_file(std::string_view text, const std::vector<HindiPhraseEntry>& entries) {
    if (entries.empty()) return {};
    std::string norm = normalize_match_text(text);
    if (norm.empty()) return {};

    // 1. Exact normalized match against Devanagari `hi` or Hinglish `roman`
    for (const auto& e : entries) {
        if (!e.hi.empty() && normalize_match_text(e.hi) == norm) return e.file;
        if (!e.roman.empty() && normalize_match_text(e.roman) == norm) return e.file;
    }

    // 2. Exact match on a trigger phrase (prevents false positives on long essays)
    for (const auto& e : entries) {
        for (const auto& trig : e.triggers) {
            std::string nt = normalize_match_text(trig);
            if (!nt.empty() && nt == norm) return e.file;
        }
    }

    // 3. For short assistant/care notifications (<= 140 bytes), match longest clear trigger substring
    if (norm.size() <= 140) {
        std::string best_file;
        size_t best_len = 0;
        for (const auto& e : entries) {
            for (const auto& trig : e.triggers) {
                std::string nt = normalize_match_text(trig);
                // Require at least 4 chars so words like "hi" or "no" don't hijack unrelated sentences
                if (nt.size() < 4) continue;
                size_t pos = norm.find(nt);
                if (pos == std::string::npos) continue;
                bool left_ok = (pos == 0 || norm[pos - 1] == ' ');
                bool right_ok = (pos + nt.size() == norm.size() || norm[pos + nt.size()] == ' ');
                if (left_ok && right_ok && nt.size() > best_len) {
                    best_len = nt.size();
                    best_file = e.file;
                }
            }
        }
        if (!best_file.empty()) return best_file;
    }

    return {};
}

bool check_default_mic_muted(std::string& warning_out) {
    warning_out.clear();
    IMMDeviceEnumerator* en = nullptr;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                  __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&en));
    if (FAILED(hr) || !en) return false;

    IMMDevice* dev = nullptr;
    hr = en->GetDefaultAudioEndpoint(eCapture, eMultimedia, &dev);
    en->Release();
    if (FAILED(hr) || !dev) {
        warning_out = "No microphone found. Connect a mic and retry.";
        return true;
    }

    IAudioEndpointVolume* vol = nullptr;
    hr = dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&vol));
    dev->Release();
    if (FAILED(hr) || !vol) return false;

    BOOL muted = FALSE;
    float level = 1.0f;
    vol->GetMute(&muted);
    vol->GetMasterVolumeLevelScalar(&level);
    vol->Release();

    if (muted) {
        warning_out = "Your mic is muted in Windows! Press mic-unmute key or Sound Settings.";
        return true;
    }
    if (level < 0.02f) {
        warning_out = "Your mic volume is 0%. Turn up mic volume in Sound Settings.";
        return true;
    }
    return false;
}

std::string markdown_to_speech(std::string_view md) {
    std::string out;
    out.reserve(md.size());
    bool in_fence = false;
    bool line_start = true;
    size_t i = 0;
    const size_t n = md.size();

    while (i < n) {
        if (line_start && i + 2 < n &&
            ((md[i] == '`' && md[i + 1] == '`' && md[i + 2] == '`') ||
             (md[i] == '~' && md[i + 1] == '~' && md[i + 2] == '~'))) {
            in_fence = !in_fence;
            if (in_fence) out += " [code omitted] ";
            while (i < n && md[i] != '\n') ++i;
            if (i < n) ++i;
            line_start = true;
            continue;
        }
        if (in_fence) { line_start = (md[i] == '\n'); ++i; continue; }
        if (line_start) {
            if (md[i] == '#') { while (i < n && (md[i] == '#' || md[i] == ' ')) ++i; line_start = false; continue; }
            if (md[i] == '>' && i + 1 < n && md[i + 1] == ' ') { i += 2; line_start = false; continue; }
            if ((md[i] == '-' || md[i] == '*') && i + 1 < n && md[i + 1] == ' ') { i += 2; line_start = false; continue; }
        }
        char c = md[i];
        if (c == '\n') {
            if (!out.empty() && out.back() != ' ' && out.back() != '.') out.push_back(' ');
            line_start = true; ++i; continue;
        }
        line_start = false;
        if (c == '[') {
            size_t close_b = md.find(']', i + 1);
            if (close_b != std::string_view::npos && close_b + 1 < n && md[close_b + 1] == '(') {
                size_t close_p = md.find(')', close_b + 2);
                if (close_p != std::string_view::npos) {
                    out.append(md.substr(i + 1, close_b - (i + 1)));
                    i = close_p + 1;
                    continue;
                }
            }
        }
        if (c == '*' || c == '`' || c == '~' || c == '\r') { ++i; continue; }
        out.push_back(c);
        ++i;
    }

    constexpr size_t kMaxSpokenChars = 1200;
    if (out.size() > kMaxSpokenChars) {
        out.resize(kMaxSpokenChars);
        while (!out.empty() && (static_cast<unsigned char>(out.back()) & 0xC0) == 0x80) out.pop_back();
        if (!out.empty() && (static_cast<unsigned char>(out.back()) & 0x80) != 0) out.pop_back();
        out += "...";
    }
    return trim_copy(out);
}

VoiceEngine::~VoiceEngine() {
    shutdown();
}

void VoiceEngine::shutdown() {
    stop_listening();
    tts_gen_.fetch_add(1, std::memory_order_relaxed);
    speaking_.store(false, std::memory_order_relaxed);
    if (listen_thread_.joinable()) listen_thread_.join();
    if (tts_wait_thread_.joinable()) tts_wait_thread_.join();
    stop_whisper_worker();
    if (voice_en_) {
        auto* v = static_cast<ISpVoice*>(voice_en_);
        v->Speak(nullptr, SPF_PURGEBEFORESPEAK | SPF_ASYNC, nullptr);
        v->Release();
        voice_en_ = nullptr;
    }
    if (voice_hi_) {
        auto* v = static_cast<ISpVoice*>(voice_hi_);
        v->Speak(nullptr, SPF_PURGEBEFORESPEAK | SPF_ASYNC, nullptr);
        v->Release();
        voice_hi_ = nullptr;
    }
    active_sapi_voice_ = nullptr;
}

void VoiceEngine::ensure_hindi_pack_loaded() {
    if (hindi_pack_loaded_) return;
    hindi_pack_loaded_ = true;
    hindi_audio_dir_ = find_hindi_audio_dir();
    if (hindi_audio_dir_.empty()) return;
    std::wstring jp = find_hindi_phrases_json();
    if (!jp.empty()) load_hindi_phrases_json(jp, hindi_phrases_);
}

std::wstring VoiceEngine::resolve_hindi_clip(const std::string& clean_text) const {
    if (hindi_audio_dir_.empty() || hindi_phrases_.empty()) return {};
    std::string fname = match_hindi_phrase_file(clean_text, hindi_phrases_);
    if (fname.empty()) return {};
    std::wstring full = hindi_audio_dir_ + L"\\" + utf8_to_wide(fname);
    if (GetFileAttributesW(full.c_str()) != INVALID_FILE_ATTRIBUTES) return full;
    return {};
}

bool VoiceEngine::ensure_tts_en_locked() {
    if (voice_en_) return true;
    voice_en_ = create_sapi_voice_with_pref(false);
    return voice_en_ != nullptr;
}

bool VoiceEngine::ensure_tts_hi_locked() {
    if (voice_hi_) return true;
    voice_hi_ = create_sapi_voice_with_pref(true);
    return voice_hi_ != nullptr;
}

void VoiceEngine::mci_play_worker(std::wstring path, uint64_t gen, bool notify_on_done) {
    // Open, play, poll, and close on the SAME thread (MCI aliases are thread-local!)
    std::wstring open_cmd = L"open \"" + path + L"\" type mpegvideo alias siku_hi_clip";
    mciSendStringW(L"close siku_hi_clip", nullptr, 0, nullptr);
    if (mciSendStringW(open_cmd.c_str(), nullptr, 0, nullptr) != 0) {
        if (tts_gen_.load(std::memory_order_relaxed) == gen) {
            speaking_.store(false, std::memory_order_relaxed);
            if (notify_on_done && notify_hwnd_) PostMessageW(notify_hwnd_, WM_APP_VOICE_TTS_DONE, 0, 0);
        }
        return;
    }

    mciSendStringW(L"play siku_hi_clip", nullptr, 0, nullptr);
    while (tts_gen_.load(std::memory_order_relaxed) == gen) {
        wchar_t mode[64]{};
        if (mciSendStringW(L"status siku_hi_clip mode", mode, 64, nullptr) != 0) break;
        if (_wcsicmp(mode, L"playing") != 0) break;
        Sleep(60);
    }
    mciSendStringW(L"stop siku_hi_clip", nullptr, 0, nullptr);
    mciSendStringW(L"close siku_hi_clip", nullptr, 0, nullptr);

    if (tts_gen_.load(std::memory_order_relaxed) == gen) {
        speaking_.store(false, std::memory_order_relaxed);
        if (notify_on_done) {
            Sleep(200);
            if (tts_gen_.load(std::memory_order_relaxed) == gen && notify_hwnd_) {
                PostMessageW(notify_hwnd_, WM_APP_VOICE_TTS_DONE, 0, 0);
            }
        }
    }
}

bool VoiceEngine::speak(const std::string& text_or_markdown, bool notify_on_done) {
    std::string clean = markdown_to_speech(text_or_markdown);
    if (clean.empty()) {
        if (notify_on_done && notify_hwnd_) PostMessageW(notify_hwnd_, WM_APP_VOICE_TTS_DONE, 0, 0);
        return false;
    }

    // Cancel any previous playback cleanly before starting the next clip/utterance
    uint64_t gen = tts_gen_.fetch_add(1, std::memory_order_relaxed) + 1;
    if (active_sapi_voice_) {
        static_cast<ISpVoice*>(active_sapi_voice_)->Speak(nullptr, SPF_ASYNC | SPF_PURGEBEFORESPEAK, nullptr);
    }
    if (tts_wait_thread_.joinable()) tts_wait_thread_.join();

    // 1. Prefer Siku's natural MiniMax Hindi phrase pack MP3 (0 extra RAM, instant playback!)
    ensure_hindi_pack_loaded();
    std::wstring clip = resolve_hindi_clip(clean);
    if (!clip.empty()) {
        active_sapi_voice_ = nullptr;
        speaking_.store(true, std::memory_order_relaxed);
        tts_wait_thread_ = std::thread([this, clip, gen, notify_on_done]() {
            mci_play_worker(clip, gen, notify_on_done);
        });
        return true;
    }

    // 2. Fallback to SAPI 5 (Swara/Kalpana for Devanagari Hindi, Sonia/Zira for English)
    bool is_hi = contains_devanagari(clean);
    bool ok_init = is_hi ? ensure_tts_hi_locked() : ensure_tts_en_locked();
    void* chosen = is_hi ? voice_hi_ : voice_en_;
    if (!ok_init || !chosen) {
        if (notify_on_done && notify_hwnd_) PostMessageW(notify_hwnd_, WM_APP_VOICE_TTS_DONE, 0, 0);
        return false;
    }

    std::wstring w = utf8_to_wide(clean);
    auto* v = static_cast<ISpVoice*>(chosen);
    active_sapi_voice_ = v;
    speaking_.store(true, std::memory_order_relaxed);
    HRESULT hr = v->Speak(w.c_str(), SPF_ASYNC | SPF_PURGEBEFORESPEAK, nullptr);
    if (FAILED(hr)) {
        speaking_.store(false, std::memory_order_relaxed);
        if (notify_on_done && notify_hwnd_) PostMessageW(notify_hwnd_, WM_APP_VOICE_TTS_DONE, 0, 0);
        return false;
    }
    if (notify_on_done) tts_wait_thread_ = std::thread([this, v, gen]() { tts_wait_worker(v, gen); });
    return true;
}

void VoiceEngine::tts_wait_worker(void* sapi_voice, uint64_t gen) {
    auto* v = static_cast<ISpVoice*>(sapi_voice);
    while (v && tts_gen_.load(std::memory_order_relaxed) == gen) {
        HRESULT hr = v->WaitUntilDone(120);
        if (hr == S_OK || FAILED(hr)) break;
    }
    if (tts_gen_.load(std::memory_order_relaxed) == gen) {
        speaking_.store(false, std::memory_order_relaxed);
        Sleep(250);
        if (tts_gen_.load(std::memory_order_relaxed) == gen && notify_hwnd_) {
            PostMessageW(notify_hwnd_, WM_APP_VOICE_TTS_DONE, 0, 0);
        }
    }
}

void VoiceEngine::stop_speaking() {
    tts_gen_.fetch_add(1, std::memory_order_relaxed);
    speaking_.store(false, std::memory_order_relaxed);
    if (active_sapi_voice_) {
        static_cast<ISpVoice*>(active_sapi_voice_)->Speak(nullptr, SPF_ASYNC | SPF_PURGEBEFORESPEAK, nullptr);
    }
}

void VoiceEngine::stop_whisper_worker() {
    std::lock_guard<std::mutex> lock(whisper_mutex_);
    if (whisper_stdin_w_) {
        DWORD w = 0;
        const char* quit = "{\"cmd\":\"quit\"}\n";
        WriteFile(static_cast<HANDLE>(whisper_stdin_w_), quit, static_cast<DWORD>(strlen(quit)), &w, nullptr);
        CloseHandle(static_cast<HANDLE>(whisper_stdin_w_));
        whisper_stdin_w_ = nullptr;
    }
    if (whisper_stdout_r_) {
        CloseHandle(static_cast<HANDLE>(whisper_stdout_r_));
        whisper_stdout_r_ = nullptr;
    }
    if (whisper_proc_) {
        WaitForSingleObject(static_cast<HANDLE>(whisper_proc_), 500);
        TerminateProcess(static_cast<HANDLE>(whisper_proc_), 0);
        CloseHandle(static_cast<HANDLE>(whisper_proc_));
        whisper_proc_ = nullptr;
    }
    if (whisper_job_) {
        CloseHandle(static_cast<HANDLE>(whisper_job_));
        whisper_job_ = nullptr;
    }
}

bool VoiceEngine::ensure_whisper_worker() {
    std::lock_guard<std::mutex> lock(whisper_mutex_);
    if (whisper_unavailable_) return false;
    if (whisper_proc_) {
        DWORD ec = 0;
        if (GetExitCodeProcess(static_cast<HANDLE>(whisper_proc_), &ec) && ec == STILL_ACTIVE) {
            return true;
        }
        CloseHandle(static_cast<HANDLE>(whisper_proc_));
        whisper_proc_ = nullptr;
        if (whisper_stdin_w_) { CloseHandle(static_cast<HANDLE>(whisper_stdin_w_)); whisper_stdin_w_ = nullptr; }
        if (whisper_stdout_r_) { CloseHandle(static_cast<HANDLE>(whisper_stdout_r_)); whisper_stdout_r_ = nullptr; }
    }

    std::wstring script = find_whisper_script();
    if (script.empty()) {
        whisper_unavailable_ = true;
        return false;
    }

    SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
    HANDLE in_r = nullptr, in_w = nullptr, out_r = nullptr, out_w = nullptr;
    if (!CreatePipe(&in_r, &in_w, &sa, 0) || !CreatePipe(&out_r, &out_w, &sa, 0)) {
        whisper_unavailable_ = true;
        return false;
    }
    SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = in_r;
    si.hStdOutput = out_w;
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);

    std::wstring cmd = L"python -u \"" + script + L"\"";
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, nullptr, nullptr, &si, &pi);
    CloseHandle(in_r);
    CloseHandle(out_w);
    if (!ok) {
        CloseHandle(in_w);
        CloseHandle(out_r);
        whisper_unavailable_ = true;
        return false;
    }
    CloseHandle(pi.hThread);

    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof(info));
        AssignProcessToJobObject(job, pi.hProcess);
    }

    // Wait for {"ready": true} (model loads in ~3-8s once per session!)
    std::string ready_line;
    bool ready = false;
    if (read_pipe_line(out_r, ready_line, 30000)) {
        json::Value v;
        if (json::parse(ready_line, v) && v.at_path({"ready"}).as_bool(false)) {
            ready = true;
        }
    }
    if (!ready) {
        TerminateProcess(pi.hProcess, 0);
        CloseHandle(pi.hProcess);
        CloseHandle(in_w);
        CloseHandle(out_r);
        if (job) CloseHandle(job);
        whisper_unavailable_ = true;
        return false;
    }

    whisper_job_ = job;
    whisper_proc_ = pi.hProcess;
    whisper_stdin_w_ = in_w;
    whisper_stdout_r_ = out_r;
    return true;
}

bool VoiceEngine::transcribe_with_whisper(const std::wstring& wav_path, std::string& text_out, std::string& err_out) {
    text_out.clear();
    err_out.clear();
    if (!ensure_whisper_worker()) {
        err_out = "Whisper STT unavailable";
        return false;
    }
    std::lock_guard<std::mutex> lock(whisper_mutex_);
    json::Value req = json::Value::object();
    req["wav"] = json::Value::string(wide_to_utf8(wav_path));
    req["lang"] = json::Value::string(stt_lang_);
    std::string line = json::stringify(req, false) + "\n";

    DWORD w = 0;
    if (!WriteFile(static_cast<HANDLE>(whisper_stdin_w_), line.data(), static_cast<DWORD>(line.size()), &w, nullptr)) {
        err_out = "Whisper pipe write failed";
        return false;
    }

    std::string resp_line;
    if (!read_pipe_line(static_cast<HANDLE>(whisper_stdout_r_), resp_line, 30000)) {
        err_out = "Whisper transcription timed out";
        return false;
    }

    json::Value resp;
    if (!json::parse(resp_line, resp) || !resp.is_object()) {
        err_out = "Invalid Whisper response";
        return false;
    }
    if (!resp.at_path({"ok"}).as_bool(false)) {
        err_out = resp.at_path({"error"}).as_string("Whisper error");
        return false;
    }
    text_out = trim_copy(resp.at_path({"text"}).as_string());
    return true;
}

bool VoiceEngine::record_utterance_wav(const std::wstring& wav_path, int timeout_seconds, bool& heard_speech) {
    heard_speech = false;
    constexpr uint32_t kRate = 16000;
    constexpr size_t kChunkSamples = 1600; // 100 ms per chunk
    constexpr int kNumBufs = 4;

    WAVEFORMATEX wfx{};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 1;
    wfx.nSamplesPerSec = kRate;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = 2;
    wfx.nAvgBytesPerSec = kRate * 2;

    HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HWAVEIN hwi = nullptr;
    UINT dev_id = choose_wavein_device();
    if (waveInOpen(&hwi, dev_id, &wfx, reinterpret_cast<DWORD_PTR>(ev), 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
        if (dev_id != WAVE_MAPPER &&
            waveInOpen(&hwi, WAVE_MAPPER, &wfx, reinterpret_cast<DWORD_PTR>(ev), 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
            CloseHandle(ev);
            return false;
        }
    }

    std::vector<std::vector<int16_t>> bufs(kNumBufs, std::vector<int16_t>(kChunkSamples));
    std::vector<WAVEHDR> hdrs(kNumBufs);
    for (int i = 0; i < kNumBufs; ++i) {
        hdrs[i].lpData = reinterpret_cast<LPSTR>(bufs[i].data());
        hdrs[i].dwBufferLength = static_cast<DWORD>(kChunkSamples * sizeof(int16_t));
        waveInPrepareHeader(hwi, &hdrs[i], sizeof(WAVEHDR));
        waveInAddBuffer(hwi, &hdrs[i], sizeof(WAVEHDR));
    }

    std::vector<int16_t> pcm;
    pcm.reserve(kRate * 10);
    std::vector<int16_t> preroll;
    preroll.reserve(kChunkSamples * 3);

    waveInStart(hwi);

    double noise_floor = 0.0;
    int calib_chunks = 0;
    bool speaking_now = false;
    int silence_chunks = 0;
    int speech_chunks = 0;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeout_seconds);
    auto max_total = std::chrono::steady_clock::now() + std::chrono::seconds(timeout_seconds + 12);

    while (!stop_listen_flag_.load(std::memory_order_relaxed) &&
           std::chrono::steady_clock::now() < deadline &&
           std::chrono::steady_clock::now() < max_total) {
        WaitForSingleObject(ev, 100);
        for (int i = 0; i < kNumBufs; ++i) {
            if (!(hdrs[i].dwFlags & WHDR_DONE)) continue;
            size_t got = hdrs[i].dwBytesRecorded / sizeof(int16_t);
            if (got > 0) {
                double rms = compute_rms(bufs[i].data(), got);
                if (calib_chunks < 3) {
                    noise_floor = (noise_floor * calib_chunks + rms) / (calib_chunks + 1);
                    ++calib_chunks;
                    preroll.insert(preroll.end(), bufs[i].data(), bufs[i].data() + got);
                } else {
                    double thresh = std::max(360.0, noise_floor * 2.8);
                    if (!speaking_now) {
                        if (rms >= thresh) {
                            speaking_now = true;
                            heard_speech = true;
                            speech_chunks = 1;
                            silence_chunks = 0;
                            hearing_speech_.store(true, std::memory_order_relaxed);
                            if (notify_hwnd_) PostMessageW(notify_hwnd_, WM_APP_VOICE_STATUS, 2, 0);
                            pcm.insert(pcm.end(), preroll.begin(), preroll.end());
                            pcm.insert(pcm.end(), bufs[i].data(), bufs[i].data() + got);
                            deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                        } else {
                            noise_floor = noise_floor * 0.92 + rms * 0.08;
                            preroll.insert(preroll.end(), bufs[i].data(), bufs[i].data() + got);
                            if (preroll.size() > kChunkSamples * 3) {
                                preroll.erase(preroll.begin(), preroll.begin() + (preroll.size() - kChunkSamples * 3));
                            }
                        }
                    } else {
                        pcm.insert(pcm.end(), bufs[i].data(), bufs[i].data() + got);
                        if (rms >= thresh * 0.65) {
                            ++speech_chunks;
                            silence_chunks = 0;
                        } else {
                            ++silence_chunks;
                            if (silence_chunks >= 11 && speech_chunks >= 2) {
                                goto done_recording;
                            }
                        }
                        if (pcm.size() >= kRate * 12) goto done_recording;
                    }
                }
            }
            waveInAddBuffer(hwi, &hdrs[i], sizeof(WAVEHDR));
        }
    }

done_recording:
    waveInStop(hwi);
    waveInReset(hwi);
    for (int i = 0; i < kNumBufs; ++i) waveInUnprepareHeader(hwi, &hdrs[i], sizeof(WAVEHDR));
    waveInClose(hwi);
    CloseHandle(ev);

    if (!heard_speech || pcm.size() < kRate / 4) return false;
    return write_pcm16_wav(wav_path, pcm, kRate);
}

bool VoiceEngine::start_listening(int timeout_seconds) {
    if (listening_.load(std::memory_order_relaxed)) return false;
    stop_speaking();
    if (listen_thread_.joinable()) listen_thread_.join();

    std::string mic_warn;
    if (check_default_mic_muted(mic_warn)) {
        if (notify_hwnd_) PostMessageW(notify_hwnd_, WM_APP_VOICE_STATUS, 0, reinterpret_cast<LPARAM>(new std::string(mic_warn)));
        return false;
    }

    listening_.store(true, std::memory_order_relaxed);
    hearing_speech_.store(false, std::memory_order_relaxed);
    transcribing_.store(false, std::memory_order_relaxed);
    stop_listen_flag_.store(false, std::memory_order_relaxed);
    if (notify_hwnd_) PostMessageW(notify_hwnd_, WM_APP_VOICE_STATUS, 1, 0);

    listen_thread_ = std::thread([this, timeout_seconds]() { listen_worker(timeout_seconds); });
    return true;
}

void VoiceEngine::stop_listening() {
    stop_listen_flag_.store(true, std::memory_order_relaxed);
}

void VoiceEngine::listen_worker(int timeout_seconds) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    auto finish = [&](const std::string& text, const std::string& err, bool heard_sound) {
        listening_.store(false, std::memory_order_relaxed);
        hearing_speech_.store(false, std::memory_order_relaxed);
        transcribing_.store(false, std::memory_order_relaxed);
        if (notify_hwnd_) {
            if (!text.empty()) {
                PostMessageW(notify_hwnd_, WM_APP_VOICE_TEXT, 0, reinterpret_cast<LPARAM>(new std::string(text)));
            }
            if (!err.empty()) {
                PostMessageW(notify_hwnd_, WM_APP_VOICE_STATUS, 0, reinterpret_cast<LPARAM>(new std::string(err)));
            } else {
                PostMessageW(notify_hwnd_, WM_APP_VOICE_STATUS, heard_sound ? 3 : 0, 0);
            }
        }
        CoUninitialize();
    };

    std::string mic_warn;
    if (check_default_mic_muted(mic_warn)) {
        finish("", mic_warn, false);
        return;
    }

    if (!whisper_unavailable_ && !find_whisper_script().empty()) {
        if (!whisper_proc_) {
            if (notify_hwnd_) PostMessageW(notify_hwnd_, WM_APP_VOICE_STATUS, 4, 0);
            ensure_whisper_worker();
            if (!whisper_unavailable_ && notify_hwnd_) {
                PostMessageW(notify_hwnd_, WM_APP_VOICE_STATUS, 1, 0);
            }
        }

        if (!whisper_unavailable_) {
            wchar_t tmp_dir[MAX_PATH]{};
            GetTempPathW(MAX_PATH, tmp_dir);
            std::wstring wav = std::wstring(tmp_dir) + L"siku_utterance.wav";

            bool heard = false;
            bool ok_rec = record_utterance_wav(wav, timeout_seconds, heard);
            if (!ok_rec) {
                DeleteFileW(wav.c_str());
                finish("", "", heard);
                return;
            }

            hearing_speech_.store(false, std::memory_order_relaxed);
            transcribing_.store(true, std::memory_order_relaxed);
            if (notify_hwnd_) PostMessageW(notify_hwnd_, WM_APP_VOICE_STATUS, 4, 0);

            std::string text, err;
            bool ok_tx = transcribe_with_whisper(wav, text, err);
            DeleteFileW(wav.c_str());
            if (ok_tx) {
                finish(text, "", heard);
                return;
            }
            finish("", "", heard);
            return;
        }
    }

    listen_sapi_fallback(timeout_seconds);
    CoUninitialize();
}

void VoiceEngine::listen_sapi_fallback(int timeout_seconds) {
    auto finish = [&](const std::string& text, const std::string& err, bool heard_sound) {
        listening_.store(false, std::memory_order_relaxed);
        hearing_speech_.store(false, std::memory_order_relaxed);
        transcribing_.store(false, std::memory_order_relaxed);
        if (notify_hwnd_) {
            if (!text.empty()) PostMessageW(notify_hwnd_, WM_APP_VOICE_TEXT, 0, reinterpret_cast<LPARAM>(new std::string(text)));
            if (!err.empty()) PostMessageW(notify_hwnd_, WM_APP_VOICE_STATUS, 0, reinterpret_cast<LPARAM>(new std::string(err)));
            else PostMessageW(notify_hwnd_, WM_APP_VOICE_STATUS, heard_sound ? 3 : 0, 0);
        }
    };

    ISpRecognizer* rec = nullptr;
    if (FAILED(CoCreateInstance(CLSID_SpInprocRecognizer, nullptr, CLSCTX_ALL, IID_ISpRecognizer, reinterpret_cast<void**>(&rec))) || !rec) {
        finish("", "Speech recognizer unavailable.", false);
        return;
    }

    ISpObjectToken* chosen_tok = nullptr;
    ISpObjectTokenCategory* cat = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_SpObjectTokenCategory, nullptr, CLSCTX_ALL, IID_ISpObjectTokenCategory, reinterpret_cast<void**>(&cat))) && cat) {
        if (SUCCEEDED(cat->SetId(SPCAT_AUDIOIN, FALSE))) {
            IEnumSpObjectTokens* en = nullptr;
            if (SUCCEEDED(cat->EnumTokens(nullptr, nullptr, &en)) && en) {
                ULONG count = 0; en->GetCount(&count);
                int best_rank = 999;
                for (ULONG i = 0; i < count; ++i) {
                    ISpObjectToken* tok = nullptr;
                    if (en->Next(1, &tok, nullptr) != S_OK || !tok) break;
                    wchar_t* desc = nullptr; int rank = 50;
                    if (SUCCEEDED(tok->GetStringValue(nullptr, &desc)) && desc) {
                        std::string dl = to_lower_ascii(wide_to_utf8(desc));
                        CoTaskMemFree(desc);
                        if (dl.find("stereo mix") != std::string::npos || dl.find("cable output") != std::string::npos) rank = 900;
                        else if (dl.find("microphone") != std::string::npos) rank = 0;
                    }
                    if (rank < best_rank) { if (chosen_tok) chosen_tok->Release(); chosen_tok = tok; best_rank = rank; }
                    else tok->Release();
                }
                en->Release();
            }
        }
        cat->Release();
    }
    if (!chosen_tok || FAILED(rec->SetInput(chosen_tok, TRUE))) {
        if (chosen_tok) chosen_tok->Release();
        rec->Release();
        finish("", "No usable microphone found.", false);
        return;
    }
    chosen_tok->Release();

    ISpRecoContext* ctx = nullptr;
    if (FAILED(rec->CreateRecoContext(&ctx)) || !ctx) { rec->Release(); finish("", "Speech context error.", false); return; }
    ULONGLONG interest = SPFEI(SPEI_SOUND_START) | SPFEI(SPEI_HYPOTHESIS) | SPFEI(SPEI_RECOGNITION) | SPFEI(SPEI_FALSE_RECOGNITION);
    ctx->SetInterest(interest, interest);
    ctx->SetNotifyWin32Event();
    ctx->SetContextState(SPCS_ENABLED);
    HANDLE hEvent = ctx->GetNotifyEventHandle();

    ISpRecoGrammar* gram = nullptr;
    if (FAILED(ctx->CreateGrammar(1, &gram)) || !gram ||
        FAILED(gram->LoadDictation(nullptr, SPLO_STATIC)) ||
        FAILED(gram->SetGrammarState(SPGS_ENABLED)) ||
        FAILED(gram->SetDictationState(SPRS_ACTIVE))) {
        if (gram) gram->Release();
        ctx->Release(); rec->Release();
        finish("", "Could not start offline dictation.", false);
        return;
    }
    rec->SetRecoState(SPRST_ACTIVE_ALWAYS);

    std::string recognized, last_hyp;
    bool heard_sound = false;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeout_seconds);
    while (!stop_listen_flag_.load(std::memory_order_relaxed) && std::chrono::steady_clock::now() < deadline) {
        if (WaitForSingleObject(hEvent, 100) == WAIT_OBJECT_0) {
            SPEVENT ev{}; ULONG fetched = 0;
            while (ctx->GetEvents(1, &ev, &fetched) == S_OK && fetched > 0) {
                if (ev.eEventId == SPEI_SOUND_START) {
                    heard_sound = true;
                    hearing_speech_.store(true, std::memory_order_relaxed);
                    if (notify_hwnd_) PostMessageW(notify_hwnd_, WM_APP_VOICE_STATUS, 2, 0);
                } else if (ev.eEventId == SPEI_HYPOTHESIS && ev.lParam) {
                    auto* r = reinterpret_cast<ISpRecoResult*>(ev.lParam);
                    wchar_t* wt = nullptr;
                    if (SUCCEEDED(r->GetText(static_cast<ULONG>(SP_GETWHOLEPHRASE), static_cast<ULONG>(SP_GETWHOLEPHRASE), TRUE, &wt, nullptr)) && wt) {
                        last_hyp = trim_copy(wide_to_utf8(wt)); CoTaskMemFree(wt);
                        if (!last_hyp.empty() && notify_hwnd_) PostMessageW(notify_hwnd_, WM_APP_VOICE_HYPOTHESIS, 0, reinterpret_cast<LPARAM>(new std::string(last_hyp)));
                    }
                    r->Release(); continue;
                } else if (ev.eEventId == SPEI_RECOGNITION && ev.lParam) {
                    auto* r = reinterpret_cast<ISpRecoResult*>(ev.lParam);
                    wchar_t* wt = nullptr;
                    if (SUCCEEDED(r->GetText(static_cast<ULONG>(SP_GETWHOLEPHRASE), static_cast<ULONG>(SP_GETWHOLEPHRASE), TRUE, &wt, nullptr)) && wt) {
                        recognized = trim_copy(wide_to_utf8(wt)); CoTaskMemFree(wt);
                    }
                    r->Release(); break;
                }
                if (ev.elParamType == SPET_LPARAM_IS_OBJECT && ev.lParam) reinterpret_cast<IUnknown*>(ev.lParam)->Release();
            }
            if (!recognized.empty()) break;
        }
    }
    rec->SetRecoState(SPRST_INACTIVE);
    gram->SetDictationState(SPRS_INACTIVE);
    gram->UnloadDictation();
    gram->Release(); ctx->Release(); rec->Release();
    if (recognized.empty() && !last_hyp.empty() && !stop_listen_flag_.load(std::memory_order_relaxed)) recognized = last_hyp;
    finish(recognized, "", heard_sound);
}

} // namespace zephyr::voice
