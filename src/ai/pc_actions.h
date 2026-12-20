#pragma once
#include <windows.h>
#include <string>
#include <string_view>
#include <vector>

namespace zephyr::actions {

struct ActionRequest {
    std::string action;   // e.g. chrome_search, open_notepad_write, notepad_code_llm, youtube_unsubscribe, hotkey, type_text, ...
    std::string target;   // app name, url, query, filename, hotkey combo, or code topic
    std::string content;  // optional text content for write_file / open_notepad_write / clipboard_set
    int value = -1;       // optional integer (volume/brightness percent 0..100)
    bool valid = false;
    bool requires_confirm = false;
};

struct ActionResult {
    bool ok = false;
    bool cancelled = false;
    std::string summary;  // concise human-readable message (also suitable for TTS)
};

// Concise multi-step tool-calling addendum appended to the system prompt when PC Actions are enabled.
const char* system_prompt_addendum();

// Ultra-fast deterministic matcher for single AND compound spoken/typed PC commands (< 5ms).
// Handles e.g.:
//   "start chrome and search python tutorials"
//   "open notepad and write code for fibonacci in python"
//   "unsubscribe from <channel>" / "unsubscribe that channel"
//   "press ctrl+s", "maximize window", "create folder projects on desktop", "set brightness to 70%"
ActionRequest match_fast_action(std::string_view user_text);

// Extracts one or more chained JSON action requests from an LLM response.
// Supports both {"action":"...","target":"..."} and {"steps":[{"action":...}, ...]}.
std::vector<ActionRequest> parse_actions_from_llm(std::string_view llm_text);

// Backward-compatible single-action wrapper
ActionRequest parse_action_from_llm(std::string_view llm_text);

// Helper: extracts first fenced code block (or whole text if unfenced) and guesses file extension from topic/lang.
std::pair<std::string, std::string> extract_code_and_ext(std::string_view llm_response, std::string_view topic_hint);

// Executes a parsed ActionRequest safely on Windows.
// Dangerous/arbitrary actions (run_command, write_file, shutdown, restart, sleep) ALWAYS prompt via MessageBoxW.
ActionResult execute_action(const ActionRequest& req, HWND parent_hwnd);

} // namespace zephyr::actions
