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

std::wstring find_whisper_script() {
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring dir(exe);
    size_t pos = dir.find_last_of(L"\\/");
    if (pos != std::wstring::npos) dir.resize(pos);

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

} // namespace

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
    if (voice_) {
        auto* v = static_cast<ISpVoice*>(voice_);
        v->Speak(nullptr, SPF_PURGEBEFORESPEAK | SPF_ASYNC, nullptr);
        v->Release();
        voice_ = nullptr;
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

    // Wait for {"ready": true} (model loads in ~2-5s once per session!)
    std::string ready_line;
    bool ready = false;
    if (read_pipe_line(out_r, ready_line, 25000)) {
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
    std::string line = json::stringify(req, false) + "\n";

    DWORD w = 0;
    if (!WriteFile(static_cast<HANDLE>(whisper_stdin_w_), line.data(), static_cast<DWORD>(line.size()), &w, nullptr)) {
        err_out = "Whisper pipe write failed";
        return false;
    }

    std::string resp_line;
    if (!read_pipe_line(static_cast<HANDLE>(whisper_stdout_r_), resp_line, 20000)) {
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
    // Keep a tiny rolling pre-roll (300 ms) so the first syllable ("My", "Hey") is NEVER clipped!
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
                            // Include pre-roll so the opening consonant/syllable isn't cut off!
                            pcm.insert(pcm.end(), preroll.begin(), preroll.end());
                            pcm.insert(pcm.end(), bufs[i].data(), bufs[i].data() + got);
                            deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                        } else {
                            // Slowly track ambient noise + keep last 300ms pre-roll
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
                            // Stop cleanly ~1.1 s after user stops speaking!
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

bool VoiceEngine::ensure_tts_locked() {
    if (voice_) return true;
    ISpVoice* v = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_ALL, IID_ISpVoice, reinterpret_cast<void**>(&v));
    if (FAILED(hr) || !v) return false;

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
    voice_ = v;
    return true;
}

bool VoiceEngine::speak(const std::string& text_or_markdown, bool notify_on_done) {
    std::string clean = markdown_to_speech(text_or_markdown);
    if (clean.empty()) {
        if (notify_on_done && notify_hwnd_) PostMessageW(notify_hwnd_, WM_APP_VOICE_TTS_DONE, 0, 0);
        return false;
    }
    if (!ensure_tts_locked()) {
        if (notify_on_done && notify_hwnd_) PostMessageW(notify_hwnd_, WM_APP_VOICE_TTS_DONE, 0, 0);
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
        if (notify_on_done && notify_hwnd_) PostMessageW(notify_hwnd_, WM_APP_VOICE_TTS_DONE, 0, 0);
        return false;
    }
    if (notify_on_done) tts_wait_thread_ = std::thread([this, gen]() { tts_wait_worker(gen); });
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
        Sleep(250);
        if (tts_gen_.load(std::memory_order_relaxed) == gen && notify_hwnd_) {
            PostMessageW(notify_hwnd_, WM_APP_VOICE_TTS_DONE, 0, 0);
        }
    }
}

void VoiceEngine::stop_speaking() {
    tts_gen_.fetch_add(1, std::memory_order_relaxed);
    speaking_.store(false, std::memory_order_relaxed);
    if (voice_) static_cast<ISpVoice*>(voice_)->Speak(nullptr, SPF_ASYNC | SPF_PURGEBEFORESPEAK, nullptr);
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

    // Prefer accurate offline faster-whisper when available!
    if (!whisper_unavailable_ && !find_whisper_script().empty()) {
        // Warm up model on first mic click while showing Transcribing/Loading briefly if not started yet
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

    // Fallback: built-in Windows SAPI 5 dictation (when faster-whisper isn't installed)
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
