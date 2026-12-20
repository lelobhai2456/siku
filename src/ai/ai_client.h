#pragma once
#include "app/types.h"
#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace zephyr::ai {

class AiClient {
public:
    AiClient();
    ~AiClient();

    AiClient(const AiClient&) = delete;
    AiClient& operator=(const AiClient&) = delete;

    using DeltaCallback = std::function<void(const std::string& delta, double ttft_ms)>;
    using DoneCallback  = std::function<void(const StreamDelta& summary)>;

    // Starts an asynchronous streaming chat request.
    // Returns false if a request is already active.
    bool start_stream(
        ProviderType provider,
        const ProviderConfig& cfg,
        const std::string& system_prompt,
        const std::vector<ChatMessage>& context,
        float temperature,
        int max_tokens,
        DeltaCallback on_delta,
        DoneCallback on_done
    );

    // Immediately aborts the active HTTP request and signals cancellation.
    void stop();

    bool is_streaming() const { return active_.load(std::memory_order_relaxed); }

    // Async connection test (lightweight 1-token or minimal non-stream probe)
    void test_connection_async(
        ProviderType provider,
        const ProviderConfig& cfg,
        std::function<void(bool ok, const std::string& message)> on_result
    );

    // Joins any running worker threads cleanly
    void shutdown();

private:
    void set_active_handle(void* h);
    void close_active_handle();

    std::atomic<bool> active_{false};
    std::atomic<bool> cancel_requested_{false};
    std::mutex handle_mutex_;
    void* active_request_handle_ = nullptr; // HINTERNET
    std::thread worker_;
    std::thread test_worker_;
};

} // namespace zephyr::ai
