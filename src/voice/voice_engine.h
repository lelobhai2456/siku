#pragma once
#include <windows.h>
#include <atomic>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

namespace zephyr::voice {

// Custom Win32 messages posted from VoiceEngine background threads to UI thread
constexpr UINT WM_APP_VOICE_TEXT       = WM_APP + 110; // lParam = std::string* (final recognized UTF-8, UI deletes)
constexpr UINT WM_APP_VOICE_STATUS     = WM_APP + 111; // wParam: 1=listening, 2=hearing, 3=no_match, 4=transcribing, 0=stopped; lParam=optional error std::string*
constexpr UINT WM_APP_VOICE_TTS_DONE   = WM_APP + 112; // posted when async TTS playback completes (for Live Mode loop)
constexpr UINT WM_APP_VOICE_HYPOTHESIS = WM_APP + 113; // lParam = std::string* (live partial preview, UI deletes)

// Checks whether the default Windows capture microphone is muted or volume == 0.
bool check_default_mic_muted(std::string& warning_out);

// Strips Markdown formatting (code blocks, bold, headers, links) into clean natural spoken text.
std::string markdown_to_speech(std::string_view md);

// Lightweight, lazy-loaded Speech-to-Text + Text-to-Speech engine:
// - STT: Native Win32 waveIn (16 kHz mono + adaptive VAD) -> local faster-whisper worker (Job Object),
//        with automatic fallback to Windows SAPI 5 if faster-whisper isn't available.
// - TTS: Windows SAPI 5 preferring offline "Microsoft Sonia" (Natural, en-GB).
class VoiceEngine {
public:
    VoiceEngine() = default;
    ~VoiceEngine();

    VoiceEngine(const VoiceEngine&) = delete;
    VoiceEngine& operator=(const VoiceEngine&) = delete;

    void set_notify_window(HWND hwnd) { notify_hwnd_ = hwnd; }

    // Async Text-to-Speech (non-blocking). Posts WM_APP_VOICE_TTS_DONE when finished if notify_on_done=true.
    bool speak(const std::string& text_or_markdown, bool notify_on_done = false);
    void stop_speaking();
    bool is_speaking() const { return speaking_.load(std::memory_order_relaxed); }

    // Speech-to-Text: listens for one utterance on a background thread.
    bool start_listening(int timeout_seconds = 10);
    void stop_listening();
    bool is_listening() const { return listening_.load(std::memory_order_relaxed); }
    bool is_hearing_speech() const { return hearing_speech_.load(std::memory_order_relaxed); }
    bool is_transcribing() const { return transcribing_.load(std::memory_order_relaxed); }

    void shutdown();

private:
    bool ensure_tts_locked();
    void listen_worker(int timeout_seconds);
    bool record_utterance_wav(const std::wstring& wav_path, int timeout_seconds, bool& heard_speech);
    bool ensure_whisper_worker();
    bool transcribe_with_whisper(const std::wstring& wav_path, std::string& text_out, std::string& err_out);
    void stop_whisper_worker();
    void listen_sapi_fallback(int timeout_seconds);
    void tts_wait_worker(uint64_t gen);

    HWND notify_hwnd_ = nullptr;
    void* voice_ = nullptr; // ISpVoice* (lazy init)

    // Persistent faster-whisper subprocess (lazy init, killed via Job Object on exit)
    std::mutex whisper_mutex_;
    void* whisper_job_ = nullptr;
    void* whisper_proc_ = nullptr;
    void* whisper_stdin_w_ = nullptr;
    void* whisper_stdout_r_ = nullptr;
    bool whisper_unavailable_ = false;

    std::atomic<bool> listening_{false};
    std::atomic<bool> hearing_speech_{false};
    std::atomic<bool> transcribing_{false};
    std::atomic<bool> stop_listen_flag_{false};
    std::atomic<bool> speaking_{false};
    std::atomic<uint64_t> tts_gen_{0};
    std::thread listen_thread_;
    std::thread tts_wait_thread_;
};

} // namespace zephyr::voice
