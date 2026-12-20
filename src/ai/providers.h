#pragma once
#include "app/types.h"
#include <string>
#include <string_view>
#include <vector>

namespace zephyr::ai {

struct ProviderMeta {
    ProviderType type;
    const char* id;
    const char* display_name;
    const char* default_url;
    const char* default_model;
    bool requires_key;
    bool is_anthropic;
    bool is_local;
};

const ProviderMeta& get_provider_meta(ProviderType t);
const std::vector<ProviderMeta>& all_providers();

struct ParsedUrl {
    bool valid = false;
    bool use_https = true;
    std::wstring host;
    unsigned short port = 443;
    std::wstring path; // includes query string if present
};

ParsedUrl parse_url(std::string_view url);

// Applies max_context_messages & max_context_tokens budget from newest backwards
std::vector<ChatMessage> trim_context(
    const std::vector<ChatMessage>& history,
    int max_messages,
    int max_tokens
);

// Builds JSON request body for either OpenAI-compat or Anthropic Messages API
std::string build_request_body(
    ProviderType provider,
    const ProviderConfig& cfg,
    const std::string& system_prompt,
    const std::vector<ChatMessage>& context,
    float temperature,
    int max_tokens,
    bool stream = true
);

// Extracts text delta (or done/error) from a single SSE "data: ..." JSON payload
enum class SseResultKind {
    Ignore,
    Delta,
    Done,
    Error
};

struct SseParseResult {
    SseResultKind kind = SseResultKind::Ignore;
    std::string text;
};

SseParseResult parse_sse_data(ProviderType provider, std::string_view data_payload);

// Stateful SSE line splitter handling arbitrary chunk boundaries
class SseLineParser {
public:
    template <typename Callback>
    void feed(std::string_view chunk, Callback&& on_data_payload) {
        buffer_.append(chunk.data(), chunk.size());
        size_t start = 0;
        while (true) {
            size_t nl = buffer_.find('\n', start);
            if (nl == std::string::npos) break;
            std::string_view line(buffer_.data() + start, nl - start);
            if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
            if (line.size() >= 5 && line.substr(0, 5) == "data:") {
                std::string_view payload = line.substr(5);
                if (!payload.empty() && payload.front() == ' ') payload.remove_prefix(1);
                on_data_payload(payload);
            }
            start = nl + 1;
        }
        if (start > 0) {
            buffer_.erase(0, start);
        }
    }

    void reset() { buffer_.clear(); }

private:
    std::string buffer_;
};

} // namespace zephyr::ai
