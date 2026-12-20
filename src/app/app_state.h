#pragma once
#include "app/types.h"
#include "storage/database.h"
#include "ai/ai_client.h"
#include "ai/local_llama.h"
#include "ai/scheduler.h"
#include "voice/voice_engine.h"
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace zephyr {

class AppState {
public:
    AppState();
    ~AppState();

    bool init(HWND notify_hwnd);
    void shutdown();

    AppSettings& settings() { return settings_; }
    const AppSettings& settings() const { return settings_; }
    void save_settings();

    const ProviderConfig& active_provider_config() const;
    std::string active_provider_name() const;
    std::string active_model_name() const;

    // Conversations
    const std::vector<ConversationSummary>& conversations() const { return conversations_; }
    int64_t active_conversation_id() const { return active_conv_id_; }
    void refresh_conversations(const std::string& search_query = "");
    void new_conversation();
    bool select_conversation(int64_t conv_id);
    bool rename_conversation(int64_t conv_id, const std::string& title);
    bool delete_conversation(int64_t conv_id);
    bool load_older_messages();
    bool has_older_messages() const { return has_older_messages_; }

    // Messages
    std::vector<ChatMessage>& messages() { return messages_; }
    const std::vector<ChatMessage>& messages() const { return messages_; }

    // AI actions
    bool send_message(const std::string& user_text);
    bool regenerate_from(size_t assistant_msg_index);
    void stop_streaming();
    bool is_streaming() const { return ai_.is_streaming(); }
    void drain_stream_deltas(); // called on UI thread for WM_APP_STREAM_DELTA
    void finish_stream(StreamDelta* result); // called on UI thread for WM_APP_STREAM_DONE

    // Test connection, local llama, and voice engine
    void test_connection(ProviderType provider, const ProviderConfig& cfg);
    ai::LocalLlamaManager& local_llama() { return local_llama_; }
    voice::VoiceEngine& voice() { return voice_; }
    void toggle_voice_listening();
    void toggle_live_voice();
    bool is_live_voice() const { return live_voice_mode_; }
    void on_tts_finished();
    void stop_speaking();

    // Scheduler & proactive care companion (called by lightweight 10s WM_TIMER)
    bool tick_scheduler_and_care();
    int schedule_count() const { return schedule_count_; }

    // Memory pressure helper & Persistent AI Memory
    void trim_memory();
    int memory_count() const { return memory_count_; }
    std::string handle_memory_action(const std::string& action, const std::string& target);
    std::string build_memory_context();

    uint64_t messages_version() const { return messages_version_; }
    uint64_t conversations_version() const { return conversations_version_; }
    const std::string& last_search() const { return last_search_; }

    // Status message for footer/toast
    std::string status_text;

private:
    void begin_assistant_stream(int64_t conv_id, const std::vector<ChatMessage>& context);

    HWND notify_hwnd_ = nullptr;
    AppSettings settings_;
    Database db_;
    ai::AiClient ai_;
    ai::LocalLlamaManager local_llama_;
    voice::VoiceEngine voice_;

    std::vector<ConversationSummary> conversations_;
    std::vector<ChatMessage> messages_;
    int64_t active_conv_id_ = 0;
    int64_t streaming_msg_id_ = 0;
    bool has_older_messages_ = false;
    std::string last_search_;

    // Thread-safe delta handoff queue (UI thread reads, AI worker appends)
    std::mutex stream_mutex_;
    std::string pending_stream_text_;
    double pending_ttft_ms_ = 0.0;

    uint64_t messages_version_ = 0;
    uint64_t conversations_version_ = 0;
    bool live_voice_mode_ = false;
    bool pending_notepad_code_ = false;
    std::string pending_notepad_topic_;
    int memory_count_ = 0;
    int schedule_count_ = 0;
    sched::CareCompanion care_;
    int64_t session_start_ts_ = 0;
    int64_t last_care_check_ts_ = 0;
};

} // namespace zephyr
