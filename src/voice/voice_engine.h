#pragma once
#include <windows.h>
#include <atomic>
#include <string>
#include <string_view>
#include <thread>

namespace zephyr::voice {

// Custom Win32 messages posted from VoiceEngine background threads to UI thread
constexpr UINT WM_APP_VOICE_TEXT       = WM_APP + 110; // lParam = std::string* (final recognized UTF-8, UI deletes)
constexpr UINT WM_APP_VOICE_STATUS     = WM_APP + 111; // wParam = 1 listening, 2 hearing speech, 0 stopped; lParam = optional error std::string*
constexpr UINT WM_APP_VOICE_TTS_DONE   = WM_APP + 112; // posted when async TTS playback completes (for Live Mode loop)
constexpr UINT WM_APP_VOICE_HYPOTHESIS = WM_APP + 113; // lParam = std::string* (live partial transcription preview, UI deletes)

// Checks whether the default Windows capture microphone is muted or volume == 0.
// Returns true and writes a human-readable warning if unavailable/muted.
bool check_default_mic_muted(std::string& warning_out);

// Strips Markdown formatting (code blocks, bold, headers, links) into clean natural spoken text.
std::string markdown_to_speech(std::string_view md);

// Lightweight, lazy-loaded Windows SAPI 5 Speech-to-Text + Text-to-Speech engine.
// Automatically prefers offline "Microsoft Sonia" (Natural, en-GB) via NaturalVoiceSAPIAdapter.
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
    // Posts WM_APP_VOICE_HYPOTHESIS for live words, WM_APP_VOICE_TEXT for final phrase,
    // and WM_APP_VOICE_STATUS(0) when finished.
    bool start_listening(int timeout_seconds = 10);
    void stop_listening();
    bool is_listening() const { return listening_.load(std::memory_order_relaxed); }
    bool is_hearing_speech() const { return hearing_speech_.load(std::memory_order_relaxed); }

    void shutdown();

private:
    bool ensure_tts_locked();
    void listen_worker(int timeout_seconds);
    void tts_wait_worker(uint64_t gen);

    HWND notify_hwnd_ = nullptr;
    void* voice_ = nullptr; // ISpVoice* (lazy init)

    std::atomic<bool> listening_{false};
    std::atomic<bool> hearing_speech_{false};
    std::atomic<bool> stop_listen_flag_{false};
    std::atomic<bool> speaking_{false};
    std::atomic<uint64_t> tts_gen_{0};
    std::thread listen_thread_;
    std::thread tts_wait_thread_;
};

} // namespace zephyr::voice
