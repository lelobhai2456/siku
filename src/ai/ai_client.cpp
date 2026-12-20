#include "ai/ai_client.h"
#include "ai/providers.h"
#include "json/json.h"
#include "app/utf.h"
#include <windows.h>
#include <winhttp.h>
#include <chrono>

namespace zephyr::ai {

namespace {

std::string format_http_error(DWORD status, std::string_view body) {
    json::Value root;
    if (json::parse(body, root) && root.is_object()) {
        if (auto* err = root.get("error"); err) {
            if (err->is_object()) {
                std::string msg = err->at_path({"message"}).as_string();
                if (!msg.empty()) return "HTTP " + std::to_string(status) + ": " + msg;
            } else if (err->is_string() && !err->str_val.empty()) {
                return "HTTP " + std::to_string(status) + ": " + err->str_val;
            }
        }
        std::string msg = root.at_path({"message"}).as_string();
        if (!msg.empty()) return "HTTP " + std::to_string(status) + ": " + msg;
    }
    std::string hint;
    switch (status) {
        case 400: hint = "Bad request (check model name and endpoint URL)"; break;
        case 401: hint = "Unauthorized (invalid or missing API key)"; break;
        case 403: hint = "Forbidden (API key lacks access)"; break;
        case 404: hint = "Endpoint or model not found"; break;
        case 429: hint = "Rate limited or quota exceeded"; break;
        case 500: case 502: case 503: case 504: hint = "Provider server error"; break;
        default: hint = "Request failed"; break;
    }
    return "HTTP " + std::to_string(status) + ": " + hint;
}

std::string format_winhttp_error(DWORD err) {
    switch (err) {
        case ERROR_WINHTTP_CANNOT_CONNECT:    return "Cannot connect to server. Check URL or if local server is running.";
        case ERROR_WINHTTP_NAME_NOT_RESOLVED: return "Could not resolve host name. Check your internet connection.";
        case ERROR_WINHTTP_TIMEOUT:           return "Connection timed out.";
        case ERROR_WINHTTP_OPERATION_CANCELLED: return "Request cancelled.";
        case ERROR_WINHTTP_SECURE_FAILURE:    return "TLS/SSL secure connection failed.";
        case ERROR_WINHTTP_CONNECTION_ERROR:  return "Network connection was interrupted.";
        default:                              return "Network error (code " + std::to_string(err) + ").";
    }
}

std::wstring build_headers(ProviderType provider, const ProviderConfig& cfg) {
    std::wstring h = L"Content-Type: application/json\r\nAccept: text/event-stream\r\n";
    if (provider == ProviderType::Anthropic) {
        if (!cfg.api_key.empty()) {
            h += L"x-api-key: " + utf8_to_wide(cfg.api_key) + L"\r\n";
        }
        h += L"anthropic-version: 2023-06-01\r\n";
    } else if (!cfg.api_key.empty()) {
        h += L"Authorization: Bearer " + utf8_to_wide(cfg.api_key) + L"\r\n";
    }
    if (provider == ProviderType::OpenRouter) {
        h += L"X-Title: Zephyr AI\r\n";
    }
    return h;
}

bool is_retryable_status(DWORD status) {
    return status == 429 || status == 500 || status == 502 || status == 503 || status == 504;
}

bool is_retryable_winhttp_err(DWORD err) {
    return err == ERROR_WINHTTP_TIMEOUT ||
           err == ERROR_WINHTTP_CONNECTION_ERROR ||
           err == ERROR_WINHTTP_CANNOT_CONNECT;
}

} // namespace

AiClient::AiClient() = default;

AiClient::~AiClient() {
    shutdown();
}

void AiClient::set_active_handle(void* h) {
    std::lock_guard<std::mutex> lock(handle_mutex_);
    active_request_handle_ = h;
}

void AiClient::close_active_handle() {
    HINTERNET h = nullptr;
    {
        std::lock_guard<std::mutex> lock(handle_mutex_);
        h = static_cast<HINTERNET>(active_request_handle_);
        active_request_handle_ = nullptr;
    }
    if (h) {
        WinHttpCloseHandle(h);
    }
}

void AiClient::stop() {
    if (active_.load(std::memory_order_relaxed)) {
        cancel_requested_.store(true, std::memory_order_relaxed);
        close_active_handle();
    }
}

void AiClient::shutdown() {
    stop();
    if (worker_.joinable()) worker_.join();
    if (test_worker_.joinable()) test_worker_.join();
}

bool AiClient::start_stream(
    ProviderType provider,
    const ProviderConfig& cfg,
    const std::string& system_prompt,
    const std::vector<ChatMessage>& context,
    float temperature,
    int max_tokens,
    DeltaCallback on_delta,
    DoneCallback on_done
) {
    if (active_.load(std::memory_order_relaxed)) return false;
    if (worker_.joinable()) worker_.join();

    active_.store(true, std::memory_order_relaxed);
    cancel_requested_.store(false, std::memory_order_relaxed);

    // Copy inputs by value for thread safety
    std::string body = build_request_body(provider, cfg, system_prompt, context, temperature, max_tokens, true);
    ProviderConfig cfg_copy = cfg;

    worker_ = std::thread([this, provider, cfg_copy = std::move(cfg_copy), body = std::move(body),
                           on_delta = std::move(on_delta), on_done = std::move(on_done)]() mutable {
        using clock = std::chrono::steady_clock;
        auto t_start = clock::now();
        StreamDelta summary;
        bool got_first_token = false;

        ParsedUrl url = parse_url(cfg_copy.base_url);
        if (!url.valid) {
            summary.error = "Invalid API endpoint URL. Please check Settings.";
            summary.finished = true;
            active_.store(false, std::memory_order_relaxed);
            if (on_done) on_done(summary);
            return;
        }

        const auto& meta = get_provider_meta(provider);
        if (meta.requires_key && trim_copy(cfg_copy.api_key).empty()) {
            summary.error = std::string("API key is required for ") + meta.display_name + ". Open Settings to add your key.";
            summary.finished = true;
            active_.store(false, std::memory_order_relaxed);
            if (on_done) on_done(summary);
            return;
        }

        std::wstring headers = build_headers(provider, cfg_copy);
        const int max_retries = meta.is_local ? 1 : 2;
        DWORD last_err = 0;
        DWORD last_status = 0;
        std::string last_err_body;

        for (int attempt = 0; attempt <= max_retries; ++attempt) {
            if (cancel_requested_.load(std::memory_order_relaxed)) {
                summary.cancelled = true;
                break;
            }
            if (attempt > 0) {
                int delay_ms = attempt == 1 ? 600 : 1600;
                for (int i = 0; i < delay_ms / 50; ++i) {
                    if (cancel_requested_.load(std::memory_order_relaxed)) break;
                    Sleep(50);
                }
                if (cancel_requested_.load(std::memory_order_relaxed)) {
                    summary.cancelled = true;
                    break;
                }
            }

            HINTERNET hSession = WinHttpOpen(
                L"ZephyrAI/1.0",
                WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                WINHTTP_NO_PROXY_NAME,
                WINHTTP_NO_PROXY_BYPASS,
                0
            );
            if (!hSession) {
                last_err = GetLastError();
                continue;
            }

            // Reasonable timeouts: fast fail on unreachable hosts, generous receive timeout for local LLMs
            WinHttpSetTimeouts(hSession, 10000, 15000, 30000, meta.is_local ? 180000 : 90000);

            HINTERNET hConnect = WinHttpConnect(hSession, url.host.c_str(), url.port, 0);
            if (!hConnect) {
                last_err = GetLastError();
                WinHttpCloseHandle(hSession);
                if (!is_retryable_winhttp_err(last_err)) break;
                continue;
            }

            DWORD flags = url.use_https ? WINHTTP_FLAG_SECURE : 0;
            HINTERNET hRequest = WinHttpOpenRequest(
                hConnect, L"POST", url.path.c_str(), nullptr,
                WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags
            );
            if (!hRequest) {
                last_err = GetLastError();
                WinHttpCloseHandle(hConnect);
                WinHttpCloseHandle(hSession);
                break;
            }

            set_active_handle(hRequest);

            BOOL sent = WinHttpSendRequest(
                hRequest,
                headers.c_str(), static_cast<DWORD>(headers.size()),
                const_cast<char*>(body.data()), static_cast<DWORD>(body.size()),
                static_cast<DWORD>(body.size()), 0
            );

            if (!sent) {
                last_err = GetLastError();
                close_active_handle();
                WinHttpCloseHandle(hConnect);
                WinHttpCloseHandle(hSession);
                if (cancel_requested_.load(std::memory_order_relaxed)) {
                    summary.cancelled = true;
                    break;
                }
                if (is_retryable_winhttp_err(last_err)) continue;
                break;
            }

            if (!WinHttpReceiveResponse(hRequest, nullptr)) {
                last_err = GetLastError();
                close_active_handle();
                WinHttpCloseHandle(hConnect);
                WinHttpCloseHandle(hSession);
                if (cancel_requested_.load(std::memory_order_relaxed)) {
                    summary.cancelled = true;
                    break;
                }
                if (is_retryable_winhttp_err(last_err)) continue;
                break;
            }

            DWORD status = 0;
            DWORD status_size = sizeof(status);
            WinHttpQueryHeaders(
                hRequest,
                WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX,
                &status, &status_size, WINHTTP_NO_HEADER_INDEX
            );
            last_status = status;

            if (status < 200 || status >= 300) {
                std::string err_body;
                char buf[4096];
                DWORD read = 0;
                while (err_body.size() < 16384 && WinHttpReadData(hRequest, buf, sizeof(buf), &read) && read > 0) {
                    err_body.append(buf, read);
                }
                last_err_body = std::move(err_body);
                close_active_handle();
                WinHttpCloseHandle(hConnect);
                WinHttpCloseHandle(hSession);
                if (is_retryable_status(status) && attempt < max_retries) {
                    continue;
                }
                summary.error = format_http_error(status, last_err_body);
                break;
            }

            // Stream SSE chunks cleanly
            SseLineParser parser;
            std::string pending_batch;
            pending_batch.reserve(256);
            auto last_flush = clock::now();
            bool stream_done = false;
            std::string stream_error;
            std::string raw_fallback;

            auto flush_batch = [&]() {
                if (!pending_batch.empty() && on_delta) {
                    on_delta(pending_batch, summary.ttft_ms);
                    pending_batch.clear();
                    last_flush = clock::now();
                }
            };

            char buf[4096];
            DWORD read = 0;
            while (!cancel_requested_.load(std::memory_order_relaxed) && !stream_done) {
                // Ensure handle wasn't closed by stop()
                {
                    std::lock_guard<std::mutex> lock(handle_mutex_);
                    if (!active_request_handle_) break;
                }
                if (!WinHttpReadData(hRequest, buf, sizeof(buf), &read)) {
                    DWORD e = GetLastError();
                    if (!cancel_requested_.load(std::memory_order_relaxed) && e != ERROR_WINHTTP_OPERATION_CANCELLED) {
                        last_err = e;
                    }
                    break;
                }
                if (read == 0) break;

                if (!got_first_token && raw_fallback.size() < 16384) {
                    raw_fallback.append(buf, read);
                }

                parser.feed(std::string_view(buf, read), [&](std::string_view payload) {
                    auto res = parse_sse_data(provider, payload);
                    if (res.kind == SseResultKind::Delta) {
                        if (!got_first_token) {
                            got_first_token = true;
                            summary.ttft_ms = std::chrono::duration<double, std::milli>(clock::now() - t_start).count();
                        }
                        pending_batch += res.text;
                        // Batch deltas at ~25ms to minimize UI thread message overhead
                        auto now = clock::now();
                        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_flush).count() >= 25 ||
                            pending_batch.size() >= 128) {
                            flush_batch();
                        }
                    } else if (res.kind == SseResultKind::Done) {
                        stream_done = true;
                    } else if (res.kind == SseResultKind::Error) {
                        stream_error = std::move(res.text);
                        stream_done = true;
                    }
                });
            }

            flush_batch();

            // Fallback: if server ignored stream:true and returned a plain JSON response
            if (!got_first_token && stream_error.empty() && !cancel_requested_.load(std::memory_order_relaxed) && !raw_fallback.empty()) {
                auto res = parse_sse_data(provider, raw_fallback);
                if (res.kind == SseResultKind::Delta && on_delta) {
                    got_first_token = true;
                    summary.ttft_ms = std::chrono::duration<double, std::milli>(clock::now() - t_start).count();
                    on_delta(res.text, summary.ttft_ms);
                } else if (res.kind == SseResultKind::Error) {
                    stream_error = res.text;
                }
            }

            close_active_handle();
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);

            if (cancel_requested_.load(std::memory_order_relaxed)) {
                summary.cancelled = true;
            } else if (!stream_error.empty()) {
                summary.error = stream_error;
            } else if (!got_first_token && last_err != 0) {
                summary.error = format_winhttp_error(last_err);
            }
            // Success or non-retryable terminal state
            last_err = 0;
            last_status = 200;
            break;
        }

        if (!summary.cancelled && summary.error.empty() && !got_first_token) {
            if (last_status >= 400) summary.error = format_http_error(last_status, last_err_body);
            else if (last_err != 0) summary.error = format_winhttp_error(last_err);
        }

        summary.total_ms = std::chrono::duration<double, std::milli>(clock::now() - t_start).count();
        summary.finished = true;
        active_.store(false, std::memory_order_relaxed);
        if (on_done) on_done(summary);
    });

    return true;
}

void AiClient::test_connection_async(
    ProviderType provider,
    const ProviderConfig& cfg,
    std::function<void(bool ok, const std::string& message)> on_result
) {
    if (test_worker_.joinable()) test_worker_.join();

    ProviderConfig cfg_copy = cfg;
    test_worker_ = std::thread([provider, cfg_copy = std::move(cfg_copy), on_result = std::move(on_result)]() {
        ParsedUrl url = parse_url(cfg_copy.base_url);
        if (!url.valid) {
            if (on_result) on_result(false, "Invalid URL format.");
            return;
        }
        const auto& meta = get_provider_meta(provider);
        if (meta.requires_key && trim_copy(cfg_copy.api_key).empty()) {
            if (on_result) on_result(false, "Please enter an API key first.");
            return;
        }

        std::vector<ChatMessage> ping(1);
        ping[0].role = Role::User;
        ping[0].content = "Reply with: OK";
        std::string body = build_request_body(provider, cfg_copy, "", ping, 0.0f, 8, false);
        std::wstring headers = build_headers(provider, cfg_copy);

        HINTERNET hSession = WinHttpOpen(L"ZephyrAI/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!hSession) {
            if (on_result) on_result(false, "Failed to initialize WinHTTP.");
            return;
        }
        WinHttpSetTimeouts(hSession, 8000, 8000, 15000, 20000);

        HINTERNET hConnect = WinHttpConnect(hSession, url.host.c_str(), url.port, 0);
        if (!hConnect) {
            DWORD e = GetLastError();
            WinHttpCloseHandle(hSession);
            if (on_result) on_result(false, format_winhttp_error(e));
            return;
        }

        DWORD flags = url.use_https ? WINHTTP_FLAG_SECURE : 0;
        HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"POST", url.path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
        if (!hRequest) {
            DWORD e = GetLastError();
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
            if (on_result) on_result(false, format_winhttp_error(e));
            return;
        }

        auto t0 = std::chrono::steady_clock::now();
        BOOL ok = WinHttpSendRequest(hRequest, headers.c_str(), static_cast<DWORD>(headers.size()),
                                     const_cast<char*>(body.data()), static_cast<DWORD>(body.size()),
                                     static_cast<DWORD>(body.size()), 0) &&
                  WinHttpReceiveResponse(hRequest, nullptr);

        if (!ok) {
            DWORD e = GetLastError();
            WinHttpCloseHandle(hRequest);
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
            if (on_result) on_result(false, format_winhttp_error(e));
            return;
        }

        DWORD status = 0, sz = sizeof(status);
        WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);

        std::string resp;
        char buf[2048];
        DWORD read = 0;
        while (resp.size() < 8192 && WinHttpReadData(hRequest, buf, sizeof(buf), &read) && read > 0) {
            resp.append(buf, read);
        }
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();

        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);

        if (status >= 200 && status < 300) {
            if (on_result) on_result(true, "Connected! (" + std::to_string(ms) + " ms)");
        } else {
            if (on_result) on_result(false, format_http_error(status, resp));
        }
    });
}

} // namespace zephyr::ai
