# Siku — Ultra-Fast, Lightweight Pink & Winter Desktop AI Assistant

A native **Windows 10/11** desktop AI assistant built in **C++20 + Win32 + Direct2D** specifically optimized for **low-end PCs (down to 2 GB RAM)**, featuring **offline neural voice control**, **persistent SQLite memory**, and **full Windows PC automation** in a **`536 KB`** standalone executable.

![Siku — Pink & Winter AI](bench/preview_siku_winter.png)

No Electron. No Chromium/WebView2. No Python runtime. No third-party DLL bloat.

---

## Highlights

- **Ultra-Lightweight Native Stack:** C++20 (`MSVC /O2 /Os /GL /LTCG /MT`) + Software Direct2D/DirectWrite + built-in `winsqlite3.dll` + delay-loaded WinHTTP / SAPI 5 / WIC.
- **Pink & Winter UI:** Two crisp themes — **Winter Sakura Snow** (Light) and **Frosted Pink Twilight** (Dark) — with pure Direct2D vector snowflakes, **0 animation timers**, and **0% idle CPU**.
- **Offline Voice Control (STT + TTS):**
  - Click **Mic** (`Ctrl+M`) for single-shot voice commands, or **`LIVE`** (`Ctrl+Shift+M`) for hands-free continuous conversation (*Listen → Think / Execute → Speak → Listen again*).
  - Live `"● LIVE: Hearing you..."` indicator + real-time partial transcription preview + instant Windows mic-mute detection + 3-timeout auto-pause.
  - Speaks replies offline with **Microsoft Sonia (Natural, en-GB)** via SAPI 5 / `NaturalVoiceSAPIAdapter` (falls back gracefully to `Aria` / `Ava` / `Zira`).
- **Persistent SQLite Memory:** Say *"Remember that..."*, *"Show memories"*, *"Forget..."*, or *"Clear memory"*. Saved facts persist across restarts and are automatically injected into AI prompts.
- **Full PC Control & Multi-Step Commands:**
  - **Browser Tabs:** *"Close tab"*, *"Close 3 tabs"*, *"Reopen tab"*, *"New tab"*, *"Next tab"*, *"Previous tab"*, *"Refresh page"*, *"Fullscreen"*, *"Scroll down / up"*
  - **Play Videos & Music:** *"Play lo-fi music in chrome"*, *"Play video \<name\>"*, *"Play music \<name\>"* (checks local `Videos`/`Music`/`Downloads` first, otherwise opens YouTube in Chrome)
  - **Open / Close ANY App, Folder, or File:** Searches known aliases **and** Start Menu `.lnk` shortcuts recursively; closes apps politely via `WM_CLOSE`
  - **Compound Commands & AI Code → Notepad:** *"Start Chrome and search python tutorials"*, *"Open Notepad and write code for fibonacci in python"*, *"Unsubscribe that channel"* (opens subscriptions page safely)
  - **System Controls:** Volume up/down/set/mute, brightness, screenshots (PNG), lock screen, window maximize/minimize/close, clipboard read/write, `system info`, `time`, typing & hotkeys
  - **Safety Confirmations:** `run_command`, `write_file`, `sleep`, `shutdown`, `restart`, and `clear_memories` **always** show a Yes/No confirmation popup before running.
- **Multiple AI Backends:** OpenAI, Google Gemini, Groq, OpenRouter, DeepSeek, Anthropic Claude, Ollama, local **`llama.cpp`** (`llama-server.exe` managed via Windows Job Object), and any custom OpenAI-compatible endpoint.
- **Security:** API keys encrypted with **Windows DPAPI** in `%LOCALAPPDATA%\ZephyrAI\config.json`. Zero telemetry. Zero background requests.

---

## Measured Benchmarks

| Metric | Value |
|---|---|
| **Executable Size** (`dist/ZephyrAI.exe`) | **536 KB** |
| **Installer Size** (`dist/ZephyrSetup.exe`) | **132 KB** |
| **Idle Private Commit RAM** *(core build)* | **~20 MB** |
| **Idle CPU Usage** | **~0%** (event-driven `GetMessageW`, zero idle timers) |
| **Markdown + Syntax Highlight** | **~0.011 ms / message** (1,000× in 11.4 ms) |
| **Unit Tests** (`zephyr_tests.exe`) | **82 / 82 passed** (0 compiler warnings) |

---

## Keyboard Shortcuts

| Shortcut | Action |
|---|---|
| `Enter` | Send message |
| `Shift + Enter` | Insert newline |
| `Ctrl + M` | Single-shot voice input (Mic) |
| `Ctrl + Shift + M` | Toggle continuous **LIVE** voice mode |
| `Ctrl + N` | New conversation |
| `Ctrl + K` | Focus search box |
| `Ctrl + B` | Toggle sidebar |
| `Ctrl + ,` | Open Settings |
| `Ctrl + C` | Copy selected text |
| `Esc` | Stop streaming / listening / LIVE mode |

---

## Quick Start

1. **Prebuilt:** Run `dist/ZephyrAI.exe` (portable) or `dist/ZephyrSetup.exe` (per-user installer).
2. **Local Offline AI (optional):** Place `llama-server.exe` (from `ggml-org/llama.cpp`) and a quantized `.gguf` model (e.g. `Qwen2.5-1.5B-Instruct Q4_K_M` for 8 GB RAM laptops) on disk, then configure them in **Settings (`Ctrl+,`) → Optional Local AI**.
   - *Hardware note:* On 2 GB RAM PCs, use a fast cloud API (Groq, Gemini Flash, OpenAI). On 4 GB+ RAM, `0.5B–1.5B Q4_K_M` models work well locally.

---

## Build from Source

Requires Windows 10/11, CMake 3.20+, and MSVC Build Tools (x64):

```powershell
# Build Release binaries
powershell -ExecutionPolicy Bypass -File .\build.ps1 -Config Release

# Run automated unit tests (82 checks)
.\build\zephyr_tests.exe

# Run startup / RAM / CPU benchmark
powershell -ExecutionPolicy Bypass -File .\bench\benchmark.ps1
```

## Project Structure

```
src/
├── main.cpp                  # wWinMain entry, PerMonitorV2 DPI, event-driven loop
├── app/                      # Core types, UTF-8/16 helpers, AppState controller
├── json/                     # Zero-dependency RFC 8259 JSON parser/serializer
├── storage/                  # DPAPI crypto, atomic config, winsqlite3 DB + memory table
├── ai/                       # WinHTTP SSE client, providers, llama.cpp manager, PC actions
├── voice/                    # Lazy SAPI 5 STT/TTS engine (prefers offline Sonia)
├── markdown/                 # Fast Markdown AST parser + single-pass syntax highlighter
└── ui/                       # Pink & Winter theme, vector icons, ChatView, Settings, MainWindow
installer/Setup.cpp           # Lightweight native per-user installer/uninstaller (132 KB)
tests/core_tests.cpp          # 82 unit tests
bench/benchmark.ps1           # Startup, RAM, and CPU benchmark script
```

## Notes
- Large local model files (`.gguf`), `llama.cpp` binaries, and `.msix` voice packs are excluded via `.gitignore`.
- Make sure your Windows microphone is unmuted in **Settings → System → Sound → Input** before using `LIVE` voice mode.
