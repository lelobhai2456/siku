#pragma once
#include "app/app_state.h"
#include <windows.h>

namespace zephyr::ui {

// Opens a clean modal Settings dialog allowing users to configure:
// - Cloud & Local AI providers (OpenAI, Gemini, Groq, OpenRouter, DeepSeek, Ollama, llama.cpp, Anthropic, Custom)
// - DPAPI-encrypted API keys with show/hide toggle
// - Endpoint URL, Model name, System prompt, Temperature, Max tokens, Context budget
// - Local llama.cpp server executable, .gguf model, port, ctx size, threads, Start/Stop
// - Dark/Light theme and Connection Test
// Returns true if user saved changes.
bool show_settings_dialog(HWND parent, AppState& state);

} // namespace zephyr::ui
