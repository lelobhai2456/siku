#include "ai/providers.h"
#include "json/json.h"
#include "app/utf.h"
#include <winhttp.h>
#include <algorithm>

namespace zephyr::ai {

const std::vector<ProviderMeta>& all_providers() {
    static const std::vector<ProviderMeta> kProviders = {
        { ProviderType::OpenAI,     "openai",     "OpenAI",               "https://api.openai.com/v1/chat/completions",                                      "gpt-4o-mini",               true,  false, false },
        { ProviderType::Gemini,     "gemini",     "Google Gemini",        "https://generativelanguage.googleapis.com/v1beta/openai/chat/completions",          "gemini-2.0-flash",          true,  false, false },
        { ProviderType::Groq,       "groq",       "Groq (Ultra-Fast)",    "https://api.groq.com/openai/v1/chat/completions",                                 "llama-3.3-70b-versatile",   true,  false, false },
        { ProviderType::OpenRouter, "openrouter", "OpenRouter",           "https://openrouter.ai/api/v1/chat/completions",                                   "openai/gpt-4o-mini",        true,  false, false },
        { ProviderType::DeepSeek,   "deepseek",   "DeepSeek",             "https://api.deepseek.com/chat/completions",                                       "deepseek-chat",             true,  false, false },
        { ProviderType::Ollama,     "ollama",     "Ollama (Local)",       "http://127.0.0.1:11434/v1/chat/completions",                                      "qwen2.5:1.5b",              false, false, true  },
        { ProviderType::LlamaCpp,   "llamacpp",   "llama.cpp (Local)",    "http://127.0.0.1:8080/v1/chat/completions",                                       "local-model",               false, false, true  },
        { ProviderType::Anthropic,  "anthropic",  "Anthropic Claude",     "https://api.anthropic.com/v1/messages",                                           "claude-3-5-haiku-latest",   true,  true,  false },
        { ProviderType::Custom,     "custom",     "Custom (OpenAI API)",  "http://127.0.0.1:8080/v1/chat/completions",                                       "default",                   false, false, false },
    };
    return kProviders;
}

const ProviderMeta& get_provider_meta(ProviderType t) {
    const auto& list = all_providers();
    size_t idx = static_cast<size_t>(t);
    if (idx < list.size()) return list[idx];
    return list[0];
}

ParsedUrl parse_url(std::string_view url) {
    ParsedUrl res;
    std::wstring wurl = utf8_to_wide(trim_copy(url));
    if (wurl.empty()) return res;

    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host_buf[256]{};
    wchar_t path_buf[1024]{};
    wchar_t extra_buf[1024]{};
    uc.lpszHostName = host_buf;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path_buf;
    uc.dwUrlPathLength = 1024;
    uc.lpszExtraInfo = extra_buf;
    uc.dwExtraInfoLength = 1024;

    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc)) {
        return res;
    }

    res.valid = true;
    res.use_https = (uc.nScheme == INTERNET_SCHEME_HTTPS);
    res.host = host_buf;
    res.port = uc.nPort ? uc.nPort : (res.use_https ? 443 : 80);
    res.path = path_buf;
    if (uc.dwExtraInfoLength > 0) res.path += extra_buf;
    if (res.path.empty()) res.path = L"/";
    return res;
}

std::vector<ChatMessage> trim_context(
    const std::vector<ChatMessage>& history,
    int max_messages,
    int max_tokens
) {
    if (history.empty()) return {};
    std::vector<ChatMessage> selected;
    int tokens_used = 0;
    int count = 0;

    for (auto it = history.rbegin(); it != history.rend(); ++it) {
        if (it->is_error || (it->role == Role::Assistant && it->content.empty())) continue;
        int tok = it->tokens_est > 0 ? it->tokens_est : estimate_tokens(it->content);
        // Always include at least the latest user message
        if (count > 0 && (count >= max_messages || tokens_used + tok > max_tokens)) {
            break;
        }
        selected.push_back(*it);
        tokens_used += tok + 4; // small overhead per message role/envelope
        ++count;
    }
    std::reverse(selected.begin(), selected.end());
    return selected;
}

std::string build_request_body(
    ProviderType provider,
    const ProviderConfig& cfg,
    const std::string& system_prompt,
    const std::vector<ChatMessage>& context,
    float temperature,
    int max_tokens,
    bool stream
) {
    const auto& meta = get_provider_meta(provider);
    json::Value root = json::Value::object();
    root["model"] = json::Value::string(cfg.model.empty() ? meta.default_model : cfg.model);
    root["stream"] = json::Value::boolean(stream);
    root["max_tokens"] = json::Value::number(max_tokens);
    root["temperature"] = json::Value::number(temperature);

    json::Value msgs = json::Value::array();

    if (meta.is_anthropic) {
        if (!system_prompt.empty()) {
            root["system"] = json::Value::string(system_prompt);
        }
        for (const auto& m : context) {
            if (m.role == Role::System) continue;
            json::Value jm = json::Value::object();
            jm["role"] = json::Value::string(role_to_string(m.role));
            jm["content"] = json::Value::string(m.content);
            msgs.push_back(std::move(jm));
        }
    } else {
        if (!system_prompt.empty()) {
            json::Value sm = json::Value::object();
            sm["role"] = json::Value::string("system");
            sm["content"] = json::Value::string(system_prompt);
            msgs.push_back(std::move(sm));
        }
        for (const auto& m : context) {
            json::Value jm = json::Value::object();
            jm["role"] = json::Value::string(role_to_string(m.role));
            jm["content"] = json::Value::string(m.content);
            msgs.push_back(std::move(jm));
        }
    }

    root["messages"] = std::move(msgs);
    return json::stringify(root, false);
}

SseParseResult parse_sse_data(ProviderType provider, std::string_view data_payload) {
    SseParseResult out;
    std::string_view trimmed = data_payload;
    while (!trimmed.empty() && (trimmed.front() == ' ' || trimmed.front() == '\t')) trimmed.remove_prefix(1);
    while (!trimmed.empty() && (trimmed.back() == ' ' || trimmed.back() == '\t' || trimmed.back() == '\r')) trimmed.remove_suffix(1);

    if (trimmed.empty()) return out;
    if (trimmed == "[DONE]") {
        out.kind = SseResultKind::Done;
        return out;
    }

    json::Value root;
    if (!json::parse(trimmed, root) || !root.is_object()) {
        return out;
    }

    // Check inline error payload
    if (auto* err = root.get("error"); err) {
        out.kind = SseResultKind::Error;
        if (err->is_object()) {
            out.text = err->at_path({"message"}).as_string("API returned an error");
        } else if (err->is_string()) {
            out.text = err->str_val;
        } else {
            out.text = "API returned an error";
        }
        return out;
    }

    if (provider == ProviderType::Anthropic) {
        std::string type = root.at_path({"type"}).as_string();
        if (type == "content_block_delta") {
            const auto& txt = root.at_path({"delta", "text"});
            if (txt.is_string() && !txt.str_val.empty()) {
                out.kind = SseResultKind::Delta;
                out.text = txt.str_val;
            }
        } else if (type == "message_stop") {
            out.kind = SseResultKind::Done;
        }
        return out;
    }

    // OpenAI-compatible format (OpenAI, Gemini compat, Groq, OpenRouter, DeepSeek, Ollama, llama.cpp, Custom)
    const auto* choices = root.get("choices");
    if (choices && choices->is_array() && !choices->arr_val.empty()) {
        const auto& first = choices->arr_val[0];
        const auto& content = first.at_path({"delta", "content"});
        if (content.is_string() && !content.str_val.empty()) {
            out.kind = SseResultKind::Delta;
            out.text = content.str_val;
            return out;
        }
        // Handle non-streaming fallback or reasoning content
        const auto& msg_content = first.at_path({"message", "content"});
        if (msg_content.is_string() && !msg_content.str_val.empty()) {
            out.kind = SseResultKind::Delta;
            out.text = msg_content.str_val;
            return out;
        }
        const auto& finish = first.at_path({"finish_reason"});
        if (finish.is_string() && (finish.str_val == "stop" || finish.str_val == "length")) {
            out.kind = SseResultKind::Done;
            return out;
        }
    }

    return out;
}

} // namespace zephyr::ai
