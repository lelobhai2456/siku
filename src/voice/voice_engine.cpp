#include "voice/voice_engine.h"
#include "app/utf.h"
#include <objbase.h>
#include <sapi.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <chrono>

namespace zephyr::voice {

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
        if (in_fence) {
            line_start = (md[i] == '\n');
            ++i;
            continue;
        }
        if (line_start) {
            if (md[i] == '#') {
                while (i < n && (md[i] == '#' || md[i] == ' ')) ++i;
                line_start = false;
                continue;
            }
            if (md[i] == '>' && i + 1 < n && md[i + 1] == ' ') {
                i += 2;
                line_start = false;
                continue;
            }
            if ((md[i] == '-' || md[i] == '*') && i + 1 < n && md[i + 1] == ' ') {
                i += 2;
                line_start = false;
                continue;
            }
        }
        char c = md[i];
        if (c == '\n') {
            if (!out.empty() && out.back() != ' ' && out.back() != '.') out.push_back(' ');
            line_start = true;
            ++i;
            continue;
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

        if (c == '*' || c == '`' || c == '~' || c == '\r') {
            ++i;
            continue;
        }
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
    if (voice_) {
        auto* v = static_cast<ISpVoice*>(voice_);
        v->Speak(nullptr, SPF_PURGEBEFORESPEAK | SPF_ASYNC, nullptr);
        v->Release();
        voice_ = nullptr;
    }
}

bool VoiceEngine::ensure_tts_locked() {
    if (voice_) return true;
    ISpVoice* v = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_ALL, IID_ISpVoice, reinterpret_cast<void**>(&v));
    if (FAILED(hr) || !v) return false;

    // Prefer offline neural "Microsoft Sonia" (no "Online" suffix) -> Aria -> Ava -> Zira -> default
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
                        if (name.find(L"Microsoft Sonia") != std::wstring::npos && !is_online) rank = 0;
                        else if (name.find(L"Sonia") != std::wstring::npos && !is_online)          rank = 1;
                        else if (name.find(L"Microsoft Aria") != std::wstring::npos && !is_online) rank = 2;
                        else if (name.find(L"Microsoft Ava") != std::wstring::npos && !is_online)  rank = 3;
                        else if (name.find(L"Sonia") != std::wstring::npos)                        rank = 4;
                        else if (name.find(L"Zira") != std::wstring::npos)                         rank = 5;
                    }
                    if (rank < best_rank) {
                        if (best) best->Release();
                        best = tok;
                        best_rank = rank;
                    } else {
                        tok->Release();
                    }
                }
                if (best) {
                    v->SetVoice(best);
                    best->Release();
                }
                en->Release();
            }
        }
        cat->Release();
    }

    v->SetRate(0);
    voice_ = v;
    return true;
}

bool VoiceEngine::speak(const std::string& text_or_markdown, bool notify_on_done) {
    std::string clean = markdown_to_speech(text_or_markdown);
    if (clean.empty()) {
        if (notify_on_done && notify_hwnd_) {
            PostMessageW(notify_hwnd_, WM_APP_VOICE_TTS_DONE, 0, 0);
        }
        return false;
    }
    if (!ensure_tts_locked()) {
        if (notify_on_done && notify_hwnd_) {
            PostMessageW(notify_hwnd_, WM_APP_VOICE_TTS_DONE, 0, 0);
        }
        return false;
    }

    uint64_t gen = tts_gen_.fetch_add(1, std::memory_order_relaxed) + 1;
    if (tts_wait_thread_.joinable()) tts_wait_thread_.join();

    std::wstring w = utf8_to_wide(clean);
    auto* v = static_cast<ISpVoice*>(voice_);
    speaking_.store(true, std::memory_order_relaxed);
    HRESULT hr = v->Speak(w.c_str(), SPF_ASYNC | SPF_PURGEBEFORESPEAK, nullptr);
    if (FAILED(hr)) {
        speaking_.store(false, std::memory_order_relaxed);
        if (notify_on_done && notify_hwnd_) {
            PostMessageW(notify_hwnd_, WM_APP_VOICE_TTS_DONE, 0, 0);
        }
        return false;
    }

    if (notify_on_done) {
        tts_wait_thread_ = std::thread([this, gen]() { tts_wait_worker(gen); });
    }
    return true;
}

void VoiceEngine::tts_wait_worker(uint64_t gen) {
    auto* v = static_cast<ISpVoice*>(voice_);
    while (v && tts_gen_.load(std::memory_order_relaxed) == gen) {
        HRESULT hr = v->WaitUntilDone(120);
        if (hr == S_OK || FAILED(hr)) break;
    }
    if (tts_gen_.load(std::memory_order_relaxed) == gen) {
        speaking_.store(false, std::memory_order_relaxed);
        Sleep(250); // brief echo guard before re-opening mic
        if (tts_gen_.load(std::memory_order_relaxed) == gen && notify_hwnd_) {
            PostMessageW(notify_hwnd_, WM_APP_VOICE_TTS_DONE, 0, 0);
        }
    }
}

void VoiceEngine::stop_speaking() {
    tts_gen_.fetch_add(1, std::memory_order_relaxed);
    speaking_.store(false, std::memory_order_relaxed);
    if (voice_) {
        auto* v = static_cast<ISpVoice*>(voice_);
        v->Speak(nullptr, SPF_ASYNC | SPF_PURGEBEFORESPEAK, nullptr);
    }
}

bool VoiceEngine::start_listening(int timeout_seconds) {
    if (listening_.load(std::memory_order_relaxed)) return false;
    stop_speaking();
    if (listen_thread_.joinable()) listen_thread_.join();

    // Check mic mute/volume immediately so the user gets instant feedback instead of infinite silence!
    std::string mic_warn;
    if (check_default_mic_muted(mic_warn)) {
        if (notify_hwnd_) {
            PostMessageW(notify_hwnd_, WM_APP_VOICE_STATUS, 0, reinterpret_cast<LPARAM>(new std::string(mic_warn)));
        }
        return false;
    }

    listening_.store(true, std::memory_order_relaxed);
    hearing_speech_.store(false, std::memory_order_relaxed);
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
        if (notify_hwnd_) {
            if (!text.empty()) {
                PostMessageW(notify_hwnd_, WM_APP_VOICE_TEXT, 0, reinterpret_cast<LPARAM>(new std::string(text)));
            }
            if (!err.empty()) {
                PostMessageW(notify_hwnd_, WM_APP_VOICE_STATUS, 0, reinterpret_cast<LPARAM>(new std::string(err)));
            } else {
                // wParam=0, lParam=0 means normal end; use WM_APP_VOICE_TEXT or timeout handling
                PostMessageW(notify_hwnd_, WM_APP_VOICE_STATUS, heard_sound ? 3 : 0, 0);
            }
        }
        CoUninitialize();
    };

    // Re-check inside worker in case mic was muted mid-session
    std::string mic_warn;
    if (check_default_mic_muted(mic_warn)) {
        finish("", mic_warn, false);
        return;
    }

    ISpRecognizer* rec = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_SpInprocRecognizer, nullptr, CLSCTX_ALL, IID_ISpRecognizer, reinterpret_cast<void**>(&rec));
    if (FAILED(hr) || !rec) {
        finish("", "Speech recognizer unavailable (check Windows Speech settings).", false);
        return;
    }

    // Enumerate real hardware audio input tokens (skip Stereo Mix & VB-Audio Virtual Cable!)
    ISpObjectToken* chosen_tok = nullptr;
    ISpObjectTokenCategory* cat = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_SpObjectTokenCategory, nullptr, CLSCTX_ALL,
                                   IID_ISpObjectTokenCategory, reinterpret_cast<void**>(&cat))) && cat) {
        if (SUCCEEDED(cat->SetId(SPCAT_AUDIOIN, FALSE))) {
            IEnumSpObjectTokens* en = nullptr;
            if (SUCCEEDED(cat->EnumTokens(nullptr, nullptr, &en)) && en) {
                ULONG count = 0;
                en->GetCount(&count);
                int best_rank = 999;
                for (ULONG i = 0; i < count; ++i) {
                    ISpObjectToken* tok = nullptr;
                    if (en->Next(1, &tok, nullptr) != S_OK || !tok) break;
                    wchar_t* desc = nullptr;
                    int rank = 50;
                    if (SUCCEEDED(tok->GetStringValue(nullptr, &desc)) && desc) {
                        std::wstring d(desc);
                        CoTaskMemFree(desc);
                        std::string dl = to_lower_ascii(wide_to_utf8(d));
                        if (dl.find("stereo mix") != std::string::npos || dl.find("cable output") != std::string::npos || dl.find("vb-audio") != std::string::npos) {
                            rank = 900; // avoid loopback/virtual devices unless nothing else exists
                        } else if (dl.find("microphone array") != std::string::npos || dl.find("microphone") != std::string::npos) {
                            rank = 0;
                        } else if (dl.find("headset") != std::string::npos || dl.find("mic") != std::string::npos) {
                            rank = 5;
                        }
                    }
                    if (rank < best_rank) {
                        if (chosen_tok) chosen_tok->Release();
                        chosen_tok = tok;
                        best_rank = rank;
                    } else {
                        tok->Release();
                    }
                }
                en->Release();
            }
        }
        cat->Release();
    }

    if (!chosen_tok || FAILED(rec->SetInput(chosen_tok, TRUE))) {
        if (chosen_tok) chosen_tok->Release();
        rec->Release();
        finish("", "No usable microphone found or mic access is disabled.", false);
        return;
    }
    chosen_tok->Release();

    ISpRecoContext* ctx = nullptr;
    hr = rec->CreateRecoContext(&ctx);
    if (FAILED(hr) || !ctx) {
        rec->Release();
        finish("", "Failed to create speech recognition context.", false);
        return;
    }

    ULONGLONG interest = SPFEI(SPEI_SOUND_START) | SPFEI(SPEI_SOUND_END) |
                         SPFEI(SPEI_HYPOTHESIS)  | SPFEI(SPEI_RECOGNITION) |
                         SPFEI(SPEI_FALSE_RECOGNITION);
    ctx->SetInterest(interest, interest);
    ctx->SetNotifyWin32Event();
    ctx->SetContextState(SPCS_ENABLED);
    HANDLE hEvent = ctx->GetNotifyEventHandle();

    ISpRecoGrammar* gram = nullptr;
    hr = ctx->CreateGrammar(1, &gram);
    if (FAILED(hr) || !gram ||
        FAILED(gram->LoadDictation(nullptr, SPLO_STATIC)) ||
        FAILED(gram->SetGrammarState(SPGS_ENABLED)) ||
        FAILED(gram->SetDictationState(SPRS_ACTIVE))) {
        if (gram) gram->Release();
        ctx->Release();
        rec->Release();
        finish("", "Could not start Windows offline speech dictation.", false);
        return;
    }

    // Explicitly activate the recognizer engine!
    rec->SetRecoState(SPRST_ACTIVE_ALWAYS);

    std::string recognized;
    std::string last_hypothesis;
    bool heard_sound = false;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeout_seconds);

    while (!stop_listen_flag_.load(std::memory_order_relaxed) && std::chrono::steady_clock::now() < deadline) {
        DWORD wait = WaitForSingleObject(hEvent, 100);
        if (wait == WAIT_OBJECT_0) {
            SPEVENT ev{};
            ULONG fetched = 0;
            while (ctx->GetEvents(1, &ev, &fetched) == S_OK && fetched > 0) {
                if (ev.eEventId == SPEI_SOUND_START) {
                    heard_sound = true;
                    hearing_speech_.store(true, std::memory_order_relaxed);
                    // Extend deadline slightly once the user starts speaking
                    deadline = std::chrono::steady_clock::now() + std::chrono::seconds(6);
                    if (notify_hwnd_) PostMessageW(notify_hwnd_, WM_APP_VOICE_STATUS, 2, 0);
                } else if (ev.eEventId == SPEI_HYPOTHESIS && ev.lParam) {
                    auto* result = reinterpret_cast<ISpRecoResult*>(ev.lParam);
                    wchar_t* wtext = nullptr;
                    if (SUCCEEDED(result->GetText(static_cast<ULONG>(SP_GETWHOLEPHRASE), static_cast<ULONG>(SP_GETWHOLEPHRASE), TRUE, &wtext, nullptr)) && wtext) {
                        last_hypothesis = trim_copy(wide_to_utf8(wtext));
                        CoTaskMemFree(wtext);
                        if (!last_hypothesis.empty() && notify_hwnd_) {
                            PostMessageW(notify_hwnd_, WM_APP_VOICE_HYPOTHESIS, 0, reinterpret_cast<LPARAM>(new std::string(last_hypothesis)));
                        }
                    }
                    result->Release();
                    continue;
                } else if (ev.eEventId == SPEI_RECOGNITION && ev.lParam) {
                    auto* result = reinterpret_cast<ISpRecoResult*>(ev.lParam);
                    wchar_t* wtext = nullptr;
                    if (SUCCEEDED(result->GetText(static_cast<ULONG>(SP_GETWHOLEPHRASE), static_cast<ULONG>(SP_GETWHOLEPHRASE), TRUE, &wtext, nullptr)) && wtext) {
                        recognized = trim_copy(wide_to_utf8(wtext));
                        CoTaskMemFree(wtext);
                    }
                    result->Release();
                    break;
                } else if (ev.eEventId == SPEI_FALSE_RECOGNITION) {
                    hearing_speech_.store(false, std::memory_order_relaxed);
                    // Fallback: if we got a decent hypothesis during speech, keep listening once more
                    if (ev.lParam && ev.elParamType == SPET_LPARAM_IS_OBJECT) {
                        reinterpret_cast<IUnknown*>(ev.lParam)->Release();
                    }
                    continue;
                }
                if (ev.elParamType == SPET_LPARAM_IS_OBJECT || ev.elParamType == SPET_LPARAM_IS_TOKEN) {
                    if (ev.lParam) reinterpret_cast<IUnknown*>(ev.lParam)->Release();
                } else if (ev.elParamType == SPET_LPARAM_IS_POINTER || ev.elParamType == SPET_LPARAM_IS_STRING) {
                    if (ev.lParam) CoTaskMemFree(reinterpret_cast<void*>(ev.lParam));
                }
            }
            if (!recognized.empty()) break;
        }
    }

    rec->SetRecoState(SPRST_INACTIVE);
    gram->SetDictationState(SPRS_INACTIVE);
    gram->UnloadDictation();
    gram->Release();
    ctx->Release();
    rec->Release();

    // If user spoke clearly and hypothesis was captured right before timeout, use it!
    if (recognized.empty() && !last_hypothesis.empty() && !stop_listen_flag_.load(std::memory_order_relaxed)) {
        recognized = last_hypothesis;
    }

    finish(recognized, "", heard_sound);
}

} // namespace zephyr::voice
