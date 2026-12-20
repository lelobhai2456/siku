#pragma once
#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>

namespace zephyr {

enum class Role {
    System,
    User,
    Assistant
};

inline const char* role_to_string(Role r) {
    switch (r) {
        case Role::System:    return "system";
        case Role::User:      return "user";
        case Role::Assistant: return "assistant";
    }
    return "user";
}

inline Role role_from_string(const std::string& s) {
    if (s == "system")    return Role::System;
    if (s == "assistant") return Role::Assistant;
    return Role::User;
}

enum class ProviderType {
    OpenAI = 0,
    Gemini = 1,
    Groq = 2,
    OpenRouter = 3,
    DeepSeek = 4,
    Ollama = 5,
    LlamaCpp = 6,
    Anthropic = 7,
    Custom = 8
};

struct ConversationSummary {
    int64_t id = 0;
    std::string title;
    std::string model;
    std::string provider;
    int64_t created_at = 0;
    int64_t updated_at = 0;
    int message_count = 0;
};

struct ChatMessage {
    int64_t id = 0;
    int64_t conversation_id = 0;
    Role role = Role::User;
    std::string content;
    int64_t created_at = 0;
    int tokens_est = 0;
    // Runtime-only UI state
    bool is_streaming = false;
    bool is_error = false;
    double latency_ms = 0.0;
    double ttft_ms = 0.0;
};

struct ProviderConfig {
    std::string base_url;
    std::string model;
    std::string api_key; // Decrypted in memory only; stored DPAPI-encrypted on disk
};

struct LocalLlamaSettings {
    std::string server_exe_path;
    std::string model_gguf_path;
    int port = 8080;
    int ctx_size = 2048;
    int threads = 2;
    bool auto_start = false;
};

struct AppSettings {
    ProviderType active_provider = ProviderType::OpenAI;
    bool dark_theme = true;
    float temperature = 0.7f;
    int max_tokens = 2048;
    int max_context_messages = 20;
    int max_context_tokens = 6000;
    std::string system_prompt = "You are a helpful, concise, and accurate AI assistant.";
    ProviderConfig providers[9];
    LocalLlamaSettings local_llama;
    int window_width = 1120;
    int window_height = 760;
    bool sidebar_open = true;
    float font_scale = 1.0f;
    bool voice_tts_enabled = true;
    bool voice_auto_send = true;
    bool pc_actions_enabled = true;
    bool proactive_care_enabled = true;
};

struct StreamDelta {
    std::string text;
    std::string error;
    bool finished = false;
    bool cancelled = false;
    double ttft_ms = 0.0;
    double total_ms = 0.0;
};

// Custom Win32 messages sent from background AI thread to UI thread
constexpr UINT WM_APP_STREAM_DELTA   = WM_APP + 101;
constexpr UINT WM_APP_STREAM_DONE    = WM_APP + 102;
constexpr UINT WM_APP_LLAMA_STATUS   = WM_APP + 103;
constexpr UINT WM_APP_TEST_RESULT    = WM_APP + 104;
constexpr UINT WM_APP_MODELS_LOADED  = WM_APP + 105;

} // namespace zephyr
