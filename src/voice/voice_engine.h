#pragma once
#include <windows.h>
#include <atomic>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace zephyr::voice {

// Custom Win32 messages posted from VoiceEngine background threads to UI thread
constexpr UINT WM_APP_VOICE_TEXT       = WM_APP + 110; // lParam = std::string* (final recognized UTF-8, UI deletes)
constexpr UINT WM_APP_VOICE_STATUS     = WM_APP + 111; // wParam: 1=listening, 2=hearing, 3=no_match, 4=transcribing, 0=stopped; lParam=optional error std::string*
constexpr UINT WM_APP_VOICE_TTS_DONE   = WM_APP + 112; // posted when async TTS playback completes (for Live Mode loop)
constexpr UINT WM_APP_VOICE_HYPOTHESIS = WM_APP + 113; // lParam = std::string* (live partial preview, UI deletes)

// Entry loaded lazily from assets/hindi_phrases.json
struct HindiPhraseEntry {
    std::string id;
    std::string file;
    std::string hi;
    std::string roman;
    std::vector<std::string> triggers;
};

// Checks whether the default Windows capture microphone is muted or volume == 0.
bool check_default_mic_muted(std::string& warning_out);

// Strips Markdown formatting (code blocks, bold, headers, links) into clean natural spoken text.
std::string markdown_to_speech(std::string_view md);

// True if UTF-8 text contains any Devanagari (Hindi) code point (U+0900..U+097F).
bool contains_devanagari(std::string_view utf8);

// Lowercases ASCII and strips common punctuation/whitespace for fuzzy phrase matching.
std::string normalize_match_text(std::string_view utf8);

// Loads Hindi phrase definitions from JSON (returns false if missing/invalid).
bool load_hindi_phrases_json(const std::wstring& json_path, std::vector<HindiPhraseEntry>& out);

// Returns the clip filename (e.g. "intro_siku.mp3") matching text, or empty string if no match.
std::string match_hindi_phrase_file(std::string_view text, const std::vector<HindiPhraseEntry>& entries);

// Lightweight, lazy-loaded Speech-to-Text + Text-to-Speech engine:
// - STT: Native Win32 waveIn (16 kHz mono + adaptive VAD) -> local faster-whisper worker (Job Object, EN+HI),
//        with automatic fallback to Windows SAPI 5 if faster-whisper isn't available.
// - TTS:
//     1) Plays matching natural Hindi MP3 clip from local_ai/voices/siku_hindi/ via Win32 MCI (0 extra RAM)
//     2) Falls back to Windows SAPI 5: "Microsoft Swara Online" (hi-IN) for Devanagari, or
//        offline "Microsoft Sonia" (en-GB) for English.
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

    // Language preference for Whisper STT: "auto", "hi", or "en".
    void set_stt_language(std::string lang) { stt_lang_ = std::move(lang); }
    const std::string& stt_language() const { return stt_lang_; }

    void shutdown();

private:
    bool ensure_tts_en_locked();
    bool ensure_tts_hi_locked();
    void ensure_hindi_pack_loaded();
    std::wstring resolve_hindi_clip(const std::string& clean_text) const;
    void mci_play_worker(std::wstring path, uint64_t gen, bool notify_on_done);

    void listen_worker(int timeout_seconds);
    bool record_utterance_wav(const std::wstring& wav_path, int timeout_seconds, bool& heard_speech);
    bool ensure_whisper_worker();
    bool transcribe_with_whisper(const std::wstring& wav_path, std::string& text_out, std::string& err_out);
    void stop_whisper_worker();
    void listen_sapi_fallback(int timeout_seconds);
    void tts_wait_worker(void* sapi_voice, uint64_t gen);

    HWND notify_hwnd_ = nullptr;
    void* voice_en_ = nullptr; // ISpVoice* (lazy init, Sonia/Aria/Ava/Zira)
    void* voice_hi_ = nullptr; // ISpVoice* (lazy init, Swara/Kalpana/Madhur)
    void* active_sapi_voice_ = nullptr;

    // Lazy-loaded Hindi phrase pack (169 natural MiniMax clips)
    bool hindi_pack_loaded_ = false;
    std::wstring hindi_audio_dir_;
    std::vector<HindiPhraseEntry> hindi_phrases_;
    std::string stt_lang_ = "auto";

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
