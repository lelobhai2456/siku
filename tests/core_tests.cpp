#include "json/json.h"
#include "storage/crypto.h"
#include "storage/database.h"
#include "ai/providers.h"
#include "ai/pc_actions.h"
#include "ai/scheduler.h"
#include "voice/voice_engine.h"
#include "markdown/md_parser.h"
#include "markdown/highlighter.h"
#include "app/utf.h"

#include <windows.h>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

static int g_passed = 0;
static int g_failed = 0;

#define CHECK(cond, msg) do { \
    if (cond) { ++g_passed; } \
    else { ++g_failed; std::cerr << "[FAIL] " << msg << " (" << __FILE__ << ":" << __LINE__ << ")\n"; } \
} while(0)

using namespace zephyr;

static void test_json() {
    json::Value v;
    std::string err;
    bool ok = json::parse(R"({"name":"Zephyr","ver":1.5,"ok":true,"arr":[1,2,{"k":"v\n\u0041"}],"nil":null})", v, &err);
    CHECK(ok, "JSON parse basic object: " + err);
    CHECK(v.at_path({"name"}).as_string() == "Zephyr", "JSON string value");
    CHECK(v.at_path({"ver"}).as_number() == 1.5, "JSON number value");
    CHECK(v.at_path({"ok"}).as_bool() == true, "JSON bool value");
    CHECK(v.at_path({"nil"}).is_null(), "JSON null value");
    CHECK(v.at_path({"arr"}).arr_val.size() == 3, "JSON array length");
    CHECK(v.at_path({"arr"}).arr_val[2].at_path({"k"}).as_string() == "v\nA", "JSON escape & unicode");

    // Roundtrip serialization
    std::string dumped = json::stringify(v, false);
    json::Value v2;
    CHECK(json::parse(dumped, v2), "JSON roundtrip parse");
    CHECK(v2.at_path({"name"}).as_string() == "Zephyr", "JSON roundtrip value");

    // Surrogate pair (emoji)
    json::Value ev;
    CHECK(json::parse(R"({"e":"\uD83D\uDE80"})", ev), "JSON surrogate pair parse");
    CHECK(ev.at_path({"e"}).as_string() == "\xF0\x9F\x9A\x80", "JSON surrogate pair UTF-8 bytes");
}

static void test_crypto() {
    std::string secret = "sk-test-1234567890-abcdef";
    std::string enc = crypto::protect_secret(secret);
    CHECK(!enc.empty() && enc.rfind("dpapi:", 0) == 0, "DPAPI encrypted prefix");
    CHECK(enc.find(secret) == std::string::npos, "DPAPI hides plaintext");
    std::string dec = crypto::unprotect_secret(enc);
    CHECK(dec == secret, "DPAPI roundtrip matches");
    CHECK(crypto::unprotect_secret("plaintext").empty(), "DPAPI rejects unprefixed plaintext");
    crypto::secure_clear(dec);
    CHECK(dec.empty(), "secure_clear empties string");
}

static void test_database() {
    wchar_t tmp_dir[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tmp_dir);
    std::wstring db_path = std::wstring(tmp_dir) + L"zephyr_unit_test.db";
    DeleteFileW(db_path.c_str());

    Database db;
    CHECK(db.open(db_path), "DB open");
    int64_t c1 = db.create_conversation("Memory optimization", "openai", "gpt-4o-mini");
    int64_t c2 = db.create_conversation("Cooking pasta", "groq", "llama-3.3-70b-versatile");
    CHECK(c1 > 0 && c2 > 0, "DB create conversations");

    int64_t m1 = db.add_message(c1, Role::User, "How do I reduce RAM usage?");
    int64_t m2 = db.add_message(c1, Role::Assistant, "Use lazy loading and bounded caches.");
    db.add_message(c2, Role::User, "Boil salted water for 8 minutes.");
    CHECK(m1 > 0 && m2 > 0, "DB add messages");

    auto list = db.list_conversations(10);
    CHECK(list.size() == 2, "DB list conversations");
    auto search = db.search_conversations("lazy loading", 10);
    CHECK(search.size() == 1 && search[0].id == c1, "DB content search");
    auto msgs = db.get_messages(c1, 50);
    CHECK(msgs.size() == 2 && msgs[0].role == Role::User && msgs[1].role == Role::Assistant, "DB get messages ordered");

    CHECK(db.rename_conversation(c2, "Pasta Recipe"), "DB rename");
    auto search2 = db.search_conversations("Pasta", 10);
    CHECK(search2.size() == 1 && search2[0].title == "Pasta Recipe", "DB search renamed title");

    CHECK(db.delete_messages_from(c1, m2), "DB delete_messages_from");
    CHECK(db.get_message_count(c1) == 1, "DB count after truncate");

    CHECK(db.delete_conversation(c1), "DB delete conversation");
    CHECK(db.list_conversations(10).size() == 1, "DB list after delete");
    db.shrink_memory();
    db.close();
    DeleteFileW(db_path.c_str());
    DeleteFileW((db_path + L"-wal").c_str());
    DeleteFileW((db_path + L"-shm").c_str());
}

static void test_sse_and_providers() {
    auto url = ai::parse_url("https://api.openai.com/v1/chat/completions");
    CHECK(url.valid && url.use_https && url.port == 443 && url.host == L"api.openai.com", "URL parse HTTPS");

    auto local = ai::parse_url("http://127.0.0.1:8080/v1/chat/completions");
    CHECK(local.valid && !local.use_https && local.port == 8080, "URL parse local HTTP");

    ai::SseLineParser parser;
    std::vector<std::string> deltas;
    bool done = false;
    // Feed deliberately split chunks across SSE lines
    parser.feed("data: {\"choices\":[{\"delta\":{\"cont", [&](std::string_view p) {
        auto r = ai::parse_sse_data(ProviderType::OpenAI, p);
        if (r.kind == ai::SseResultKind::Delta) deltas.push_back(r.text);
        if (r.kind == ai::SseResultKind::Done) done = true;
    });
    parser.feed("ent\":\"Hello\"}}]}\n\ndata: {\"choices\":[{\"delta\":{\"content\":\" world\"}}]}\r\ndata: [DONE]\n", [&](std::string_view p) {
        auto r = ai::parse_sse_data(ProviderType::OpenAI, p);
        if (r.kind == ai::SseResultKind::Delta) deltas.push_back(r.text);
        if (r.kind == ai::SseResultKind::Done) done = true;
    });
    CHECK(deltas.size() == 2 && deltas[0] == "Hello" && deltas[1] == " world", "SSE chunk boundary parsing");
    CHECK(done, "SSE [DONE] detection");

    // Anthropic SSE format
    auto ar = ai::parse_sse_data(ProviderType::Anthropic, R"({"type":"content_block_delta","delta":{"text":"Hi Claude"}})");
    CHECK(ar.kind == ai::SseResultKind::Delta && ar.text == "Hi Claude", "Anthropic SSE delta");

    // Context trimming
    std::vector<ChatMessage> hist;
    for (int i = 0; i < 10; ++i) {
        ChatMessage m;
        m.role = (i % 2 == 0) ? Role::User : Role::Assistant;
        m.content = std::string(40, 'a'); // ~10 tokens each
        m.tokens_est = 10;
        hist.push_back(m);
    }
    auto trimmed = ai::trim_context(hist, 4, 1000);
    CHECK(trimmed.size() == 4, "Context trim by message count");
    auto trimmed_tok = ai::trim_context(hist, 10, 35);
    CHECK(trimmed_tok.size() == 2 || trimmed_tok.size() == 3, "Context trim by token budget");
}

static void test_markdown_and_highlight() {
    std::string md_src = R"(
# Heading One

Here is **bold**, *italic*, and `inline_code`.

- First item
- Second item

> A quoted line

```cpp
// Comment
int main() { return 0; }
```

| ColA | ColB |
| ---- | ---- |
| 1    | 2    |
)";
    auto blocks = md::parse_markdown(md_src);
    CHECK(blocks.size() >= 6, "Markdown parses multiple block types");
    bool saw_heading = false, saw_code = false, saw_table = false, saw_quote = false;
    for (const auto& b : blocks) {
        if (b.type == md::BlockType::Heading && b.level == 1) saw_heading = true;
        if (b.type == md::BlockType::CodeBlock && b.language == "cpp") {
            saw_code = true;
            auto spans = md::highlight_code(b.text, b.language);
            CHECK(spans.size() >= 4, "Syntax highlighter detects tokens in C++");
        }
        if (b.type == md::BlockType::Table && b.table_rows.size() == 2) saw_table = true;
        if (b.type == md::BlockType::Quote) saw_quote = true;
    }
    CHECK(saw_heading && saw_code && saw_table && saw_quote, "Markdown heading/code/table/quote");

    // Benchmark Markdown parse + highlight throughput
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 1000; ++i) {
        auto bs = md::parse_markdown(md_src);
        for (const auto& b : bs) {
            if (b.type == md::BlockType::CodeBlock) {
                volatile size_t n = md::highlight_code(b.text, b.language).size();
                (void)n;
            }
        }
    }
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::cout << "[BENCH] 1000x Markdown parse + syntax highlight: " << ms << " ms (" << (ms / 1000.0) << " ms/msg)\n";
}

static void test_voice_and_pc_actions() {
    // Markdown -> natural speech stripping
    std::string spoken = voice::markdown_to_speech("# Hello\nHere is **bold** and a [link](https://example.com).\n```cpp\nint x = 1;\n```\nDone.");
    CHECK(spoken.find("**") == std::string::npos, "TTS strips bold markers");
    CHECK(spoken.find("https://example.com") == std::string::npos, "TTS strips link URL");
    CHECK(spoken.find("link") != std::string::npos, "TTS keeps link text");
    CHECK(spoken.find("int x = 1") == std::string::npos, "TTS omits code block body");
    CHECK(spoken.find("Done.") != std::string::npos, "TTS preserves trailing prose");

    // Fast-path PC action matcher
    auto a1 = actions::match_fast_action("Hey Zephyr, please open calculator.");
    CHECK(a1.valid && a1.action == "open_app" && a1.target == "calculator" && !a1.requires_confirm, "Fast action: open calculator");

    auto a2 = actions::match_fast_action("set volume to 35%");
    CHECK(a2.valid && a2.action == "volume_set" && a2.value == 35, "Fast action: set volume 35%");

    auto a3 = actions::match_fast_action("open downloads");
    CHECK(a3.valid && a3.action == "open_folder" && a3.target == "downloads", "Fast action: open downloads");

    auto a4 = actions::match_fast_action("search youtube for lo-fi coding music");
    CHECK(a4.valid && a4.action == "youtube_search" && a4.target == "lo-fi coding music", "Fast action: search youtube");

    auto a5 = actions::match_fast_action("shutdown pc");
    CHECK(a5.valid && a5.action == "shutdown" && a5.requires_confirm, "Fast action: shutdown requires confirmation");

    auto a6 = actions::match_fast_action("what is quantum entanglement?");
    CHECK(!a6.valid, "Fast action: normal question passes to LLM");

    // LLM JSON action extractor
    auto l1 = actions::parse_action_from_llm("Sure!\n```json\n{\"action\":\"open_app\",\"target\":\"notepad\"}\n```");
    CHECK(l1.valid && l1.action == "open_app" && l1.target == "notepad" && !l1.requires_confirm, "LLM action parse fenced JSON");

    auto l2 = actions::parse_action_from_llm("{\"action\":\"run_command\",\"args\":{\"command\":\"Get-Process\"}}");
    CHECK(l2.valid && l2.action == "run_command" && l2.target == "Get-Process" && l2.requires_confirm, "LLM action nested args + confirm gate");

    auto l3 = actions::parse_action_from_llm("Just a normal helpful answer with no tool call.");
    CHECK(!l3.valid, "LLM action ignores plain prose");

    // Safe execution check (non-intrusive read-only system_info & time)
    auto r_sys = actions::execute_action(actions::match_fast_action("system info"), nullptr);
    CHECK(r_sys.ok && r_sys.summary.find("RAM:") != std::string::npos, "Execute system_info returns RAM stats");
    auto r_time = actions::execute_action(actions::match_fast_action("what time is it"), nullptr);
    CHECK(r_time.ok && r_time.summary.find("It is ") != std::string::npos, "Execute time returns formatted time");

    // === Compound Live Voice & Multi-Step PC Operations ===
    auto c1 = actions::match_fast_action("start chrome and search python tutorials");
    CHECK(c1.valid && c1.action == "chrome_search" && c1.target == "python tutorials", "Compound: start chrome and search");

    auto c2 = actions::match_fast_action("Hey Siku, open chrome and go to youtube");
    CHECK(c2.valid && c2.action == "chrome_url" && c2.target == "https://www.youtube.com", "Compound: chrome go to youtube");

    auto c3 = actions::match_fast_action("unsubscribe that channel");
    CHECK(c3.valid && c3.action == "youtube_unsubscribe" && c3.target.empty(), "Compound: unsubscribe that channel");

    auto c4 = actions::match_fast_action("unsubscribe from T-Series");
    CHECK(c4.valid && c4.action == "youtube_unsubscribe" && c4.target == "t-series", "Compound: unsubscribe named channel");

    auto c5 = actions::match_fast_action("open notepad and write code for fibonacci in python");
    CHECK(c5.valid && c5.action == "notepad_code_llm" && c5.target == "fibonacci in python", "Compound: notepad write code routes to LLM");

    auto c6 = actions::match_fast_action("open notepad and write hello world");
    CHECK(c6.valid && c6.action == "open_notepad_write" && c6.content == "hello world", "Compound: notepad write plain text instant");

    auto c7 = actions::match_fast_action("press ctrl+s");
    CHECK(c7.valid && c7.action == "hotkey" && c7.target == "ctrl+s", "Fast action: hotkey ctrl+s");

    auto c8 = actions::match_fast_action("set brightness to 75%");
    CHECK(c8.valid && c8.action == "brightness_set" && c8.value == 75, "Fast action: brightness 75%");

    auto c9 = actions::match_fast_action("create folder Projects on desktop");
    CHECK(c9.valid && c9.action == "create_folder" && c9.target == "projects", "Fast action: create folder");

    auto c10 = actions::match_fast_action("sleep pc");
    CHECK(c10.valid && c10.action == "sleep" && c10.requires_confirm, "Fast action: sleep requires confirm");

    // Multi-step LLM JSON array parsing
    auto multi = actions::parse_actions_from_llm(R"({"steps":[{"action":"chrome_search","target":"rust lang"},{"action":"volume_up"}]})");
    CHECK(multi.size() == 2 && multi[0].action == "chrome_search" && multi[1].action == "volume_up", "LLM multi-step JSON array parse");

    // Code block extraction & extension detection for code-to-Notepad flow
    auto [code, ext] = actions::extract_code_and_ext("Here you go:\n```python\ndef fib(n):\n    return n\n```\n", "fibonacci");
    CHECK(ext == ".py" && code.find("def fib(n):") != std::string::npos, "Code extraction detects .py and body");

    // === Siku: Memory, Tabs, Close App, Play Video/Music ===
    auto s1 = actions::match_fast_action("Hey Siku, remember that my favorite color is pink");
    CHECK(s1.valid && s1.action == "remember" && s1.target == "my favorite color is pink", "Siku memory: remember");

    auto s2 = actions::match_fast_action("show memories");
    CHECK(s2.valid && s2.action == "list_memories", "Siku memory: list");

    auto s3 = actions::match_fast_action("forget pink");
    CHECK(s3.valid && s3.action == "forget" && s3.target == "pink", "Siku memory: forget");

    auto s4 = actions::match_fast_action("clear memory");
    CHECK(s4.valid && s4.action == "clear_memories" && s4.requires_confirm, "Siku memory: clear requires confirm");

    auto t1 = actions::match_fast_action("close tab");
    CHECK(t1.valid && t1.action == "close_tab" && t1.value == 1, "Tabs: close 1 tab");

    auto t2 = actions::match_fast_action("close 3 tabs");
    CHECK(t2.valid && t2.action == "close_tab" && t2.value == 3, "Tabs: close 3 tabs");

    auto t3 = actions::match_fast_action("reopen tab");
    CHECK(t3.valid && t3.action == "hotkey" && t3.target == "ctrl+shift+t", "Tabs: reopen tab");

    auto m1 = actions::match_fast_action("play lo-fi music in chrome");
    CHECK(m1.valid && m1.action == "youtube_search" && m1.target == "lo-fi music", "Play video/music in chrome");

    auto m2 = actions::match_fast_action("play video vacation");
    CHECK(m2.valid && m2.action == "play_video" && m2.target == "vacation", "Play local/online video");

    auto m3 = actions::match_fast_action("play music believer");
    CHECK(m3.valid && m3.action == "play_music" && m3.target == "believer", "Play local/online music");

    auto ca = actions::match_fast_action("close notepad");
    CHECK(ca.valid && ca.action == "close_app" && ca.target == "notepad", "Close app by name");

    // Regression tests: filenames containing ".com" MUST NOT open Chrome tabs!
    auto reg1 = actions::match_fast_action("open downloads folder and play Sahiba(KoshalWorld.Com).mp3");
    CHECK(reg1.valid && reg1.action == "open_folder_and_play" && reg1.target == "downloads" && reg1.content == "sahiba(koshalworld.com).mp3",
          "Regression: open downloads folder and play mp3 with .Com in name");

    auto reg2 = actions::match_fast_action("open Sahiba(KoshalWorld.Com).mp3");
    CHECK(reg2.valid && reg2.action == "play_media" && reg2.target == "sahiba(koshalworld.com).mp3",
          "Regression: open mp3 with .Com in name plays locally");

    auto reg3 = actions::match_fast_action("open downloads folder");
    CHECK(reg3.valid && reg3.action == "open_folder" && reg3.target == "downloads",
          "Open downloads folder strips trailing 'folder'");

    auto reg4 = actions::match_fast_action("open example.com");
    CHECK(reg4.valid && reg4.action == "chrome_url" && reg4.target == "https://example.com",
          "Real web URL still opens in Chrome");

    // SQLite Memory roundtrip test
    wchar_t tmp_dir[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tmp_dir);
    std::wstring mdb_path = std::wstring(tmp_dir) + L"siku_mem_test.db";
    DeleteFileW(mdb_path.c_str());
    Database mdb;
    CHECK(mdb.open(mdb_path), "Memory DB open");
    mdb.add_memory("User likes pink winter themes");
    mdb.add_memory("User prefers Sonia voice");
    CHECK(mdb.list_memories(10).size() == 2, "Memory DB list 2");
    CHECK(mdb.delete_memories_matching("Sonia") == 1, "Memory DB delete matching");
    CHECK(mdb.list_memories(10).size() == 1, "Memory DB 1 left");
    CHECK(mdb.clear_memories() && mdb.list_memories(10).empty(), "Memory DB clear");
    mdb.close();
    DeleteFileW(mdb_path.c_str());
    DeleteFileW((mdb_path + L"-wal").c_str());
    DeleteFileW((mdb_path + L"-shm").c_str());
}

static void test_scheduler_and_care() {
    // Duration parsing
    CHECK(sched::parse_duration_seconds("5 min") == 300, "Duration 5 min");
    CHECK(sched::parse_duration_seconds("1 hour 30 min") == 5400, "Duration 1h 30m");
    CHECK(sched::parse_duration_seconds("45 sec") == 45, "Duration 45 sec");
    CHECK(sched::format_duration(300) == "5 min", "Format 5 min");
    CHECK(sched::format_duration(5400) == "1 hr 30 min", "Format 1 hr 30 min");

    // Schedule command parsing
    auto s1 = sched::parse_schedule_command("Hey Siku, shutdown after 5 min");
    CHECK(s1.kind == sched::CommandKind::AddAction && s1.delay_seconds == 300 && s1.payload == "shutdown",
          "Schedule shutdown after 5 min");

    auto s2 = sched::parse_schedule_command("remind me in 10 minutes to drink water");
    CHECK(s2.kind == sched::CommandKind::AddReminder && s2.delay_seconds == 600 && s2.payload == "drink water",
          "Schedule reminder in 10 min");

    auto s3 = sched::parse_schedule_command("remind me to check tea after 2 min");
    CHECK(s3.kind == sched::CommandKind::AddReminder && s3.delay_seconds == 120 && s3.payload == "check tea",
          "Schedule reminder alternate wording");

    auto s4 = sched::parse_schedule_command("open chrome after 1 min");
    CHECK(s4.kind == sched::CommandKind::AddAction && s4.delay_seconds == 60 && s4.payload == "open chrome",
          "Schedule open chrome after 1 min");

    auto s5 = sched::parse_schedule_command("list schedules");
    CHECK(s5.kind == sched::CommandKind::List, "List schedules");

    auto s6 = sched::parse_schedule_command("cancel shutdown");
    CHECK(s6.kind == sched::CommandKind::CancelKeyword && s6.payload == "shutdown", "Cancel shutdown");

    auto s7 = sched::parse_schedule_command("cancel schedule 3");
    CHECK(s7.kind == sched::CommandKind::CancelId && s7.cancel_id == 3, "Cancel schedule #3");

    auto s8 = sched::parse_schedule_command("cancel all schedules");
    CHECK(s8.kind == sched::CommandKind::CancelAll, "Cancel all schedules");

    // Care companion greetings & continuous-work rest reminders (never spam twice!)
    sched::CareCompanion care;
    std::tm tm{};
    tm.tm_yday = 100;
    tm.tm_hour = 8; tm.tm_min = 30;
    std::string g_morn = care.check(tm, 0);
    CHECK(g_morn.find("Good morning") != std::string::npos, "Care: morning greeting");
    CHECK(care.check(tm, 5).empty(), "Care: no duplicate morning greeting");

    tm.tm_hour = 21; tm.tm_min = 0;
    std::string g_din = care.check(tm, 20);
    CHECK(g_din.find("dinner") != std::string::npos, "Care: dinner check");

    tm.tm_hour = 15; tm.tm_min = 0;
    std::string g_break90 = care.check(tm, 95);
    CHECK(g_break90.find("90 minutes") != std::string::npos, "Care: 90m stretch reminder");
    std::string g_break2h = care.check(tm, 125);
    CHECK(g_break2h.find("2 hours") != std::string::npos, "Care: 2h rest reminder");
    CHECK(care.check(tm, 130).empty(), "Care: no duplicate 2h reminder");

    // SQLite schedule persistence & pop_due_schedules test
    wchar_t tmp_dir[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tmp_dir);
    std::wstring sdb_path = std::wstring(tmp_dir) + L"siku_sched_test.db";
    DeleteFileW(sdb_path.c_str());
    Database sdb;
    CHECK(sdb.open(sdb_path), "Schedule DB open");
    int64_t id1 = sdb.add_schedule("reminder", "reminder", "drink water", "Drink water", 1000);
    int64_t id2 = sdb.add_schedule("action", "shutdown", "shutdown", "shutdown", 5000);
    CHECK(id1 > 0 && id2 > 0 && sdb.list_schedules(10).size() == 2, "Schedule DB add/list");
    auto due = sdb.pop_due_schedules(1500);
    CHECK(due.size() == 1 && due[0].target == "drink water", "Schedule DB pop due");
    CHECK(sdb.list_schedules(10).size() == 1, "Schedule DB 1 remaining");
    CHECK(sdb.cancel_schedules_matching("shutdown") == 1 && sdb.list_schedules(10).empty(), "Schedule DB cancel matching");
    sdb.close();
    DeleteFileW(sdb_path.c_str());
    DeleteFileW((sdb_path + L"-wal").c_str());
    DeleteFileW((sdb_path + L"-shm").c_str());
}

static void test_hindi_voice_pack() {
    CHECK(voice::contains_devanagari("मैं सीकू हूं, आप कैसे हो?"), "Devanagari detection: Hindi");
    CHECK(voice::contains_devanagari("Hello नमस्ते!"), "Devanagari detection: mixed Hinglish");
    CHECK(!voice::contains_devanagari("Opening Chrome now."), "Devanagari detection: plain English");

    CHECK(voice::normalize_match_text("नमस्ते! मैं सीकू हूं।") == "नमस्ते मैं सीकू हूं",
          "Normalize strips Hindi danda & punctuation");
    CHECK(voice::normalize_match_text("Good Morning, Lucky!") == "good morning lucky",
          "Normalize lowercases ASCII & strips punctuation");

    std::vector<voice::HindiPhraseEntry> entries;
    bool loaded = voice::load_hindi_phrases_json(L"D:\\idk\\assets\\hindi_phrases.json", entries);
    CHECK(loaded && entries.size() == 240, "Load real 240-entry hindi_phrases.json");

    if (loaded) {
        CHECK(voice::match_hindi_phrase_file("मैं सीकू हूं, आप कैसे हो?", entries) == "intro_siku.mp3",
              "Exact Devanagari match: intro_siku.mp3");
        CHECK(voice::match_hindi_phrase_file("main siku hoon aap kaise ho", entries) == "intro_siku.mp3",
              "Exact Hinglish match: intro_siku.mp3");
        CHECK(voice::match_hindi_phrase_file("Good morning! Hope you slept well.", entries) == "good_morning_1.mp3",
              "Trigger match: morning greeting");
        CHECK(voice::match_hindi_phrase_file("Have you eaten dinner yet?", entries) == "care_dinner.mp3",
              "Trigger match: dinner check");
        CHECK(voice::match_hindi_phrase_file("Opened Chrome.", entries) == "pc_chrome.mp3",
              "Trigger match: open chrome");
        CHECK(voice::match_hindi_phrase_file("Turned volume up.", entries) == "vol_up.mp3",
              "Trigger match: volume up");
        CHECK(voice::match_hindi_phrase_file("Opened WhatsApp.", entries) == "app_whatsapp.mp3",
              "Batch 3 trigger match: open whatsapp");
        CHECK(voice::match_hindi_phrase_file("Opened VS Code.", entries) == "app_vscode.mp3",
              "Batch 3 trigger match: open vscode");
        CHECK(voice::match_hindi_phrase_file("kya haal hain sab badhiya chal raha hai", entries) == "q_kya_haal.mp3",
              "Batch 3 Hinglish match: q_kya_haal");
        CHECK(voice::match_hindi_phrase_file("This is a completely unrelated long technical explanation about quantum computing and compiler optimization passes inside LLVM.", entries).empty(),
              "No false-positive match on unrelated long English text");
    }
}

int main() {
    test_json();
    test_crypto();
    test_database();
    test_sse_and_providers();
    test_markdown_and_highlight();
    test_voice_and_pc_actions();
    test_scheduler_and_care();
    test_hindi_voice_pack();

    std::cout << "\nResults: " << g_passed << " passed, " << g_failed << " failed.\n";
    return g_failed == 0 ? 0 : 1;
}
