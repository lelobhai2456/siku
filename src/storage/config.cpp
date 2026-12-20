#include "storage/config.h"
#include "storage/crypto.h"
#include "json/json.h"
#include "app/utf.h"
#include <shlobj.h>
#include <fstream>
#include <sstream>

namespace zephyr::config {

std::wstring get_app_data_dir() {
    PWSTR path = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &path))) {
        dir = path;
        CoTaskMemFree(path);
        dir += L"\\ZephyrAI";
    } else {
        dir = L".\\ZephyrAI_Data";
    }
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

std::wstring get_config_path() {
    return get_app_data_dir() + L"\\config.json";
}

std::wstring get_db_path() {
    return get_app_data_dir() + L"\\zephyr.db";
}

AppSettings make_default_settings() {
    AppSettings s;
    s.active_provider = ProviderType::OpenAI;
    s.providers[static_cast<int>(ProviderType::OpenAI)]     = { "https://api.openai.com/v1/chat/completions", "gpt-4o-mini", "" };
    s.providers[static_cast<int>(ProviderType::Gemini)]     = { "https://generativelanguage.googleapis.com/v1beta/openai/chat/completions", "gemini-2.0-flash", "" };
    s.providers[static_cast<int>(ProviderType::Groq)]       = { "https://api.groq.com/openai/v1/chat/completions", "llama-3.3-70b-versatile", "" };
    s.providers[static_cast<int>(ProviderType::OpenRouter)] = { "https://openrouter.ai/api/v1/chat/completions", "openai/gpt-4o-mini", "" };
    s.providers[static_cast<int>(ProviderType::DeepSeek)]   = { "https://api.deepseek.com/chat/completions", "deepseek-chat", "" };
    s.providers[static_cast<int>(ProviderType::Ollama)]     = { "http://127.0.0.1:11434/v1/chat/completions", "qwen2.5:1.5b", "" };
    s.providers[static_cast<int>(ProviderType::LlamaCpp)]   = { "http://127.0.0.1:8080/v1/chat/completions", "local-model", "" };
    s.providers[static_cast<int>(ProviderType::Anthropic)]  = { "https://api.anthropic.com/v1/messages", "claude-3-5-haiku-latest", "" };
    s.providers[static_cast<int>(ProviderType::Custom)]     = { "http://127.0.0.1:8080/v1/chat/completions", "default", "" };
    return s;
}

AppSettings load_settings() {
    AppSettings s = make_default_settings();
    std::wstring path = get_config_path();

    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return s;

    DWORD fileSize = GetFileSize(hFile, nullptr);
    if (fileSize == INVALID_FILE_SIZE || fileSize == 0 || fileSize > 4 * 1024 * 1024) {
        CloseHandle(hFile);
        return s;
    }

    std::string content(fileSize, '\0');
    DWORD bytesRead = 0;
    BOOL ok = ReadFile(hFile, content.data(), fileSize, &bytesRead, nullptr);
    CloseHandle(hFile);
    if (!ok) return s;
    content.resize(bytesRead);

    json::Value root;
    if (!json::parse(content, root) || !root.is_object()) return s;

    int prov = root.at_path({"active_provider"}).as_int(0);
    if (prov >= 0 && prov < 9) s.active_provider = static_cast<ProviderType>(prov);
    s.dark_theme = root.at_path({"dark_theme"}).as_bool(true);
    s.temperature = static_cast<float>(root.at_path({"temperature"}).as_number(0.7));
    s.max_tokens = std::clamp(root.at_path({"max_tokens"}).as_int(2048), 64, 32768);
    s.max_context_messages = std::clamp(root.at_path({"max_context_messages"}).as_int(20), 2, 200);
    s.max_context_tokens = std::clamp(root.at_path({"max_context_tokens"}).as_int(6000), 500, 128000);
    if (auto* sp = root.get("system_prompt"); sp && sp->is_string()) s.system_prompt = sp->str_val;
    s.window_width = std::clamp(root.at_path({"window_width"}).as_int(1120), 640, 3840);
    s.window_height = std::clamp(root.at_path({"window_height"}).as_int(760), 480, 2160);
    s.sidebar_open = root.at_path({"sidebar_open"}).as_bool(true);
    s.font_scale = std::clamp(static_cast<float>(root.at_path({"font_scale"}).as_number(1.0)), 0.8f, 1.5f);
    s.voice_tts_enabled = root.at_path({"voice_tts_enabled"}).as_bool(true);
    s.voice_auto_send = root.at_path({"voice_auto_send"}).as_bool(true);
    s.pc_actions_enabled = root.at_path({"pc_actions_enabled"}).as_bool(true);
    s.proactive_care_enabled = root.at_path({"proactive_care_enabled"}).as_bool(true);

    if (auto* provs = root.get("providers"); provs && provs->is_array()) {
        for (size_t i = 0; i < provs->arr_val.size() && i < 9; ++i) {
            const auto& p = provs->arr_val[i];
            if (!p.is_object()) continue;
            if (auto* u = p.get("base_url"); u && u->is_string() && !u->str_val.empty())
                s.providers[i].base_url = u->str_val;
            if (auto* m = p.get("model"); m && m->is_string())
                s.providers[i].model = m->str_val;
            if (auto* k = p.get("api_key_enc"); k && k->is_string() && !k->str_val.empty())
                s.providers[i].api_key = crypto::unprotect_secret(k->str_val);
        }
    }

    if (auto* ll = root.get("local_llama"); ll && ll->is_object()) {
        s.local_llama.server_exe_path = ll->at_path({"server_exe_path"}).as_string();
        s.local_llama.model_gguf_path = ll->at_path({"model_gguf_path"}).as_string();
        s.local_llama.port = std::clamp(ll->at_path({"port"}).as_int(8080), 1024, 65535);
        s.local_llama.ctx_size = std::clamp(ll->at_path({"ctx_size"}).as_int(2048), 512, 32768);
        s.local_llama.threads = std::clamp(ll->at_path({"threads"}).as_int(2), 1, 64);
        s.local_llama.auto_start = ll->at_path({"auto_start"}).as_bool(false);
    }

    return s;
}

bool save_settings(const AppSettings& s) {
    json::Value root = json::Value::object();
    root["active_provider"] = json::Value::number(static_cast<int>(s.active_provider));
    root["dark_theme"] = json::Value::boolean(s.dark_theme);
    root["temperature"] = json::Value::number(s.temperature);
    root["max_tokens"] = json::Value::number(s.max_tokens);
    root["max_context_messages"] = json::Value::number(s.max_context_messages);
    root["max_context_tokens"] = json::Value::number(s.max_context_tokens);
    root["system_prompt"] = json::Value::string(s.system_prompt);
    root["window_width"] = json::Value::number(s.window_width);
    root["window_height"] = json::Value::number(s.window_height);
    root["sidebar_open"] = json::Value::boolean(s.sidebar_open);
    root["font_scale"] = json::Value::number(s.font_scale);
    root["voice_tts_enabled"] = json::Value::boolean(s.voice_tts_enabled);
    root["voice_auto_send"] = json::Value::boolean(s.voice_auto_send);
    root["pc_actions_enabled"] = json::Value::boolean(s.pc_actions_enabled);
    root["proactive_care_enabled"] = json::Value::boolean(s.proactive_care_enabled);

    json::Value provs = json::Value::array();
    for (int i = 0; i < 9; ++i) {
        json::Value p = json::Value::object();
        p["base_url"] = json::Value::string(s.providers[i].base_url);
        p["model"] = json::Value::string(s.providers[i].model);
        p["api_key_enc"] = json::Value::string(
            s.providers[i].api_key.empty() ? "" : crypto::protect_secret(s.providers[i].api_key)
        );
        provs.push_back(std::move(p));
    }
    root["providers"] = std::move(provs);

    json::Value ll = json::Value::object();
    ll["server_exe_path"] = json::Value::string(s.local_llama.server_exe_path);
    ll["model_gguf_path"] = json::Value::string(s.local_llama.model_gguf_path);
    ll["port"] = json::Value::number(s.local_llama.port);
    ll["ctx_size"] = json::Value::number(s.local_llama.ctx_size);
    ll["threads"] = json::Value::number(s.local_llama.threads);
    ll["auto_start"] = json::Value::boolean(s.local_llama.auto_start);
    root["local_llama"] = std::move(ll);

    std::string data = json::stringify(root, true);
    std::wstring path = get_config_path();
    std::wstring tmp = path + L".tmp";

    HANDLE hFile = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    DWORD written = 0;
    BOOL ok = WriteFile(hFile, data.data(), static_cast<DWORD>(data.size()), &written, nullptr);
    FlushFileBuffers(hFile);
    CloseHandle(hFile);
    if (!ok || written != data.size()) {
        DeleteFileW(tmp.c_str());
        return false;
    }

    return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

void clear_secrets(AppSettings& s) {
    for (int i = 0; i < 9; ++i) {
        crypto::secure_clear(s.providers[i].api_key);
    }
}

} // namespace zephyr::config
