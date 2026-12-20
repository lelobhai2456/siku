#include "app/app_state.h"
#include "storage/config.h"
#include "ai/providers.h"
#include "ai/pc_actions.h"
#include "ai/scheduler.h"
#include "app/utf.h"
#include <algorithm>
#include <chrono>
#include <ctime>
#include <shellapi.h>

namespace zephyr {

AppState::AppState() = default;

AppState::~AppState() {
    shutdown();
}

bool AppState::init(HWND notify_hwnd) {
    notify_hwnd_ = notify_hwnd;
    voice_.set_notify_window(notify_hwnd);
    settings_ = config::load_settings();
    if (!db_.open(config::get_db_path())) {
        status_text = "Database error: " + db_.last_error();
    }
    refresh_conversations("");
    memory_count_ = static_cast<int>(db_.list_memories(100).size());
    schedule_count_ = static_cast<int>(db_.list_schedules(50).size());
    session_start_ts_ = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    last_care_check_ts_ = 0;

    if (settings_.local_llama.auto_start &&
        !settings_.local_llama.server_exe_path.empty() &&
        !settings_.local_llama.model_gguf_path.empty()) {
        std::string err;
        if (!local_llama_.start(settings_.local_llama, err)) {
            status_text = err;
        }
    }
    return true;
}

void AppState::shutdown() {
    voice_.shutdown();
    ai_.shutdown();
    local_llama_.stop();
    db_.close();
    config::clear_secrets(settings_);
}

void AppState::save_settings() {
    config::save_settings(settings_);
}

const ProviderConfig& AppState::active_provider_config() const {
    int idx = static_cast<int>(settings_.active_provider);
    if (idx < 0 || idx >= 9) idx = 0;
    return settings_.providers[idx];
}

std::string AppState::active_provider_name() const {
    return ai::get_provider_meta(settings_.active_provider).display_name;
}

std::string AppState::active_model_name() const {
    const auto& cfg = active_provider_config();
    if (!cfg.model.empty()) return cfg.model;
    return ai::get_provider_meta(settings_.active_provider).default_model;
}

void AppState::refresh_conversations(const std::string& search_query) {
    last_search_ = search_query;
    conversations_ = db_.search_conversations(search_query, 200);
    ++conversations_version_;
}

void AppState::new_conversation() {
    if (ai_.is_streaming()) stop_streaming();
    active_conv_id_ = 0;
    messages_.clear();
    has_older_messages_ = false;
    ++messages_version_;
}

bool AppState::select_conversation(int64_t conv_id) {
    if (ai_.is_streaming()) stop_streaming();
    if (conv_id <= 0) {
        new_conversation();
        return true;
    }
    active_conv_id_ = conv_id;
    constexpr int kInitialPage = 120;
    messages_ = db_.get_messages(conv_id, kInitialPage, 0);
    int total = db_.get_message_count(conv_id);
    has_older_messages_ = (static_cast<int>(messages_.size()) < total);
    ++messages_version_;
    return true;
}

bool AppState::load_older_messages() {
    if (active_conv_id_ <= 0 || messages_.empty() || !has_older_messages_) return false;
    int64_t oldest_id = messages_.front().id;
    constexpr int kPage = 120;
    auto older = db_.get_messages(active_conv_id_, kPage, oldest_id);
    if (older.empty()) {
        has_older_messages_ = false;
        return false;
    }
    older.insert(older.end(), messages_.begin(), messages_.end());
    messages_ = std::move(older);
    int total = db_.get_message_count(active_conv_id_);
    has_older_messages_ = (static_cast<int>(messages_.size()) < total);
    ++messages_version_;
    return true;
}

bool AppState::rename_conversation(int64_t conv_id, const std::string& title) {
    std::string clean = trim_copy(title);
    if (clean.empty()) return false;
    bool ok = db_.rename_conversation(conv_id, clean);
    if (ok) refresh_conversations(last_search_);
    return ok;
}

bool AppState::delete_conversation(int64_t conv_id) {
    if (conv_id == active_conv_id_ && ai_.is_streaming()) stop_streaming();
    bool ok = db_.delete_conversation(conv_id);
    if (ok) {
        if (conv_id == active_conv_id_) {
            active_conv_id_ = 0;
            messages_.clear();
            has_older_messages_ = false;
            ++messages_version_;
        }
        refresh_conversations(last_search_);
    }
    return ok;
}

bool AppState::send_message(const std::string& user_text) {
    std::string trimmed = trim_copy(user_text);
    if (trimmed.empty() || ai_.is_streaming()) return false;

    const auto& meta = ai::get_provider_meta(settings_.active_provider);
    std::string model = active_model_name();

    if (active_conv_id_ <= 0) {
        std::string title = derive_title(trimmed, 46);
        active_conv_id_ = db_.create_conversation(title, meta.id, model);
        refresh_conversations(last_search_);
    }

    int tok = estimate_tokens(trimmed);
    int64_t user_msg_id = db_.add_message(active_conv_id_, Role::User, trimmed, tok);

    ChatMessage um;
    um.id = user_msg_id;
    um.conversation_id = active_conv_id_;
    um.role = Role::User;
    um.content = trimmed;
    um.tokens_est = tok;
    messages_.push_back(std::move(um));

    // 0. Task Scheduler / Reminders ("shutdown after 5 min", "remind me in 10 min to drink water", etc.)
    {
        auto sc = sched::parse_schedule_command(trimmed);
        if (sc.valid()) {
            int64_t now_ts = std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            std::string reply;
            std::string spoken;

            if (sc.kind == sched::CommandKind::List) {
                auto list = db_.list_schedules(30);
                schedule_count_ = static_cast<int>(list.size());
                if (list.empty()) {
                    spoken = "No scheduled tasks or reminders right now.";
                    reply = "**Schedule:** " + spoken;
                } else {
                    std::string out = "Scheduled tasks (" + std::to_string(list.size()) + "):\n";
                    for (const auto& e : list) {
                        int64_t left = std::max<int64_t>(0, e.trigger_at - now_ts);
                        out += "- #" + std::to_string(e.id) + " **" + e.label + "** (in " + sched::format_duration(left) + ")\n";
                    }
                    reply = "**Schedule:** " + trim_copy(out);
                    spoken = "You have " + std::to_string(list.size()) + " scheduled task" + (list.size() > 1 ? "s." : ".");
                }
            } else if (sc.kind == sched::CommandKind::CancelAll) {
                db_.clear_schedules();
                schedule_count_ = 0;
                ShellExecuteW(notify_hwnd_, L"open", L"shutdown.exe", L"/a", nullptr, SW_HIDE);
                spoken = "Cancelled all scheduled tasks.";
                reply = "**Schedule:** " + spoken;
            } else if (sc.kind == sched::CommandKind::CancelId) {
                db_.delete_schedule(sc.cancel_id);
                schedule_count_ = static_cast<int>(db_.list_schedules(50).size());
                spoken = "Cancelled schedule #" + std::to_string(sc.cancel_id) + ".";
                reply = "**Schedule:** " + spoken;
            } else if (sc.kind == sched::CommandKind::CancelKeyword) {
                int del = db_.cancel_schedules_matching(sc.payload);
                if (sc.payload == "shutdown" || sc.payload == "restart") {
                    ShellExecuteW(notify_hwnd_, L"open", L"shutdown.exe", L"/a", nullptr, SW_HIDE);
                }
                schedule_count_ = static_cast<int>(db_.list_schedules(50).size());
                spoken = del > 0
                    ? ("Cancelled " + std::to_string(del) + " scheduled " + sc.payload + " task" + (del > 1 ? "s." : "."))
                    : ("Cleared any pending " + sc.payload + ".");
                reply = "**Schedule:** " + spoken;
            } else if (sc.kind == sched::CommandKind::AddReminder) {
                int64_t id = db_.add_schedule("reminder", "reminder", sc.payload, "Remind: " + sc.payload, now_ts + sc.delay_seconds);
                schedule_count_ = static_cast<int>(db_.list_schedules(50).size());
                spoken = "Reminder #" + std::to_string(id) + " set for " + sched::format_duration(sc.delay_seconds) + ": " + sc.payload;
                reply = "**Scheduled:** " + spoken;
            } else if (sc.kind == sched::CommandKind::AddAction) {
                auto act = actions::match_fast_action(sc.payload);
                if (!act.valid) {
                    spoken = "Sorry, I couldn't understand the action to schedule: " + sc.payload;
                    reply = "**Schedule:** " + spoken;
                } else {
                    if (act.requires_confirm) {
                        std::wstring msg_box = L"Schedule this PC action in " + utf8_to_wide(sched::format_duration(sc.delay_seconds)) +
                                               L"?\n\nAction: " + utf8_to_wide(sc.payload) +
                                               L"\n\nYou can say \"cancel " + utf8_to_wide(act.action) + L"\" anytime before it runs.";
                        if (MessageBoxW(notify_hwnd_, msg_box.c_str(), L"Siku — Confirm Scheduled Action",
                                        MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
                            spoken = "Cancelled scheduling " + sc.payload + ".";
                            reply = "**Schedule:** " + spoken;
                            int atok = estimate_tokens(reply);
                            ChatMessage am;
                            am.id = db_.add_message(active_conv_id_, Role::Assistant, reply, atok);
                            am.conversation_id = active_conv_id_;
                            am.role = Role::Assistant;
                            am.content = reply;
                            am.tokens_est = atok;
                            messages_.push_back(std::move(am));
                            refresh_conversations(last_search_);
                            ++messages_version_;
                            if (settings_.voice_tts_enabled || live_voice_mode_) voice_.speak(spoken, live_voice_mode_);
                            return true;
                        }
                    }
                    int64_t id = db_.add_schedule("action", act.action, sc.payload, sc.payload, now_ts + sc.delay_seconds);
                    schedule_count_ = static_cast<int>(db_.list_schedules(50).size());
                    spoken = "Scheduled #" + std::to_string(id) + ": " + sc.payload + " in " + sched::format_duration(sc.delay_seconds) + ".";
                    reply = "**Scheduled:** " + spoken;
                }
            }

            int atok = estimate_tokens(reply);
            ChatMessage am;
            am.id = db_.add_message(active_conv_id_, Role::Assistant, reply, atok);
            am.conversation_id = active_conv_id_;
            am.role = Role::Assistant;
            am.content = reply;
            am.tokens_est = atok;
            messages_.push_back(std::move(am));
            refresh_conversations(last_search_);
            ++messages_version_;
            if (settings_.voice_tts_enabled || live_voice_mode_) voice_.speak(spoken, live_voice_mode_);
            return true;
        }
    }

    // Fast-path deterministic single & compound PC command execution (< 5ms!)
    if (settings_.pc_actions_enabled) {
        auto fast_req = actions::match_fast_action(trimmed);
        if (fast_req.valid && fast_req.action == "notepad_code_llm") {
            // Compound flow: stream real code from the AI, then automatically save & open in Notepad!
            pending_notepad_code_ = true;
            pending_notepad_topic_ = fast_req.target;
            std::vector<ChatMessage> code_ctx(1);
            code_ctx[0].role = Role::User;
            code_ctx[0].content = "Write clean, working code for: " + fast_req.target +
                                  ". Return ONLY a single fenced code block with the code.";
            begin_assistant_stream(active_conv_id_, code_ctx);
            return true;
        }
        if (fast_req.valid) {
            std::string reply;
            std::string spoken;
            if (fast_req.action == "remember" || fast_req.action == "list_memories" ||
                fast_req.action == "forget" || fast_req.action == "clear_memories") {
                if (fast_req.action == "clear_memories") {
                    int choice = MessageBoxW(notify_hwnd_, L"Clear all of Siku's saved memories?",
                                             L"Siku — Confirm Clear Memory", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
                    if (choice != IDYES) {
                        spoken = "Memory clear cancelled.";
                        reply = "**Memory:** " + spoken;
                    } else {
                        spoken = handle_memory_action(fast_req.action, fast_req.target);
                        reply = "**Memory:** " + spoken;
                    }
                } else {
                    spoken = handle_memory_action(fast_req.action, fast_req.target);
                    reply = "**Memory:** " + spoken;
                }
            } else {
                auto act_res = actions::execute_action(fast_req, notify_hwnd_);
                reply = (act_res.ok ? "**PC Action:** " : "**PC Action Failed:** ") + act_res.summary;
                spoken = act_res.summary;
            }
            int atok = estimate_tokens(reply);
            ChatMessage am;
            am.id = db_.add_message(active_conv_id_, Role::Assistant, reply, atok);
            am.conversation_id = active_conv_id_;
            am.role = Role::Assistant;
            am.content = reply;
            am.tokens_est = atok;
            messages_.push_back(std::move(am));
            refresh_conversations(last_search_);
            ++messages_version_;
            if (settings_.voice_tts_enabled || live_voice_mode_) {
                voice_.speak(spoken, live_voice_mode_);
            }
            return true;
        }
    }

    auto ctx = ai::trim_context(messages_, settings_.max_context_messages, settings_.max_context_tokens);
    begin_assistant_stream(active_conv_id_, ctx);
    return true;
}

bool AppState::regenerate_from(size_t assistant_msg_index) {
    if (ai_.is_streaming() || assistant_msg_index >= messages_.size()) return false;
    if (messages_[assistant_msg_index].role != Role::Assistant) return false;
    if (active_conv_id_ <= 0) return false;

    int64_t min_id = messages_[assistant_msg_index].id;
    if (min_id > 0) {
        db_.delete_messages_from(active_conv_id_, min_id);
    }
    messages_.resize(assistant_msg_index);
    if (messages_.empty()) {
        ++messages_version_;
        return false;
    }

    auto ctx = ai::trim_context(messages_, settings_.max_context_messages, settings_.max_context_tokens);
    begin_assistant_stream(active_conv_id_, ctx);
    return true;
}

void AppState::begin_assistant_stream(int64_t conv_id, const std::vector<ChatMessage>& context) {
    // Insert empty assistant placeholder row in memory (persist once finished to avoid HDD thrashing)
    ChatMessage am;
    am.id = 0;
    am.conversation_id = conv_id;
    am.role = Role::Assistant;
    am.is_streaming = true;
    messages_.push_back(std::move(am));
    streaming_msg_id_ = 0;
    ++messages_version_;

    {
        std::lock_guard<std::mutex> lock(stream_mutex_);
        pending_stream_text_.clear();
        pending_ttft_ms_ = 0.0;
    }

    HWND target = notify_hwnd_;
    std::string effective_sys_prompt = pending_notepad_code_
        ? "You are an expert programmer. Output ONLY one fenced code block containing complete, clean, runnable code. No extra explanation."
        : settings_.system_prompt;
    if (!pending_notepad_code_) {
        std::string mem_ctx = build_memory_context();
        if (!mem_ctx.empty()) effective_sys_prompt += mem_ctx;
    }
    if (settings_.pc_actions_enabled && !pending_notepad_code_) {
        effective_sys_prompt += actions::system_prompt_addendum();
    }
    ai_.start_stream(
        settings_.active_provider,
        active_provider_config(),
        effective_sys_prompt,
        context,
        settings_.temperature,
        settings_.max_tokens,
        [this, target](const std::string& delta, double ttft_ms) {
            {
                std::lock_guard<std::mutex> lock(stream_mutex_);
                pending_stream_text_ += delta;
                if (pending_ttft_ms_ <= 0.0 && ttft_ms > 0.0) pending_ttft_ms_ = ttft_ms;
            }
            if (target) PostMessageW(target, WM_APP_STREAM_DELTA, 0, 0);
        },
        [target](const StreamDelta& summary) {
            if (target) {
                auto* copy = new StreamDelta(summary);
                PostMessageW(target, WM_APP_STREAM_DONE, 0, reinterpret_cast<LPARAM>(copy));
            }
        }
    );
}

void AppState::drain_stream_deltas() {
    std::string chunk;
    double ttft = 0.0;
    {
        std::lock_guard<std::mutex> lock(stream_mutex_);
        if (pending_stream_text_.empty()) return;
        chunk.swap(pending_stream_text_);
        ttft = pending_ttft_ms_;
    }

    if (!messages_.empty() && messages_.back().role == Role::Assistant && messages_.back().is_streaming) {
        auto& msg = messages_.back();
        msg.content += chunk;
        if (msg.ttft_ms <= 0.0 && ttft > 0.0) msg.ttft_ms = ttft;
        ++messages_version_;
    }
}

void AppState::finish_stream(StreamDelta* result) {
    // Ensure any remaining buffered text is applied first
    drain_stream_deltas();

    if (!messages_.empty() && messages_.back().role == Role::Assistant && messages_.back().is_streaming) {
        auto& msg = messages_.back();
        msg.is_streaming = false;
        if (result) {
            msg.latency_ms = result->total_ms;
            if (msg.ttft_ms <= 0.0 && result->ttft_ms > 0.0) msg.ttft_ms = result->ttft_ms;
            if (!result->error.empty()) {
                if (msg.content.empty()) {
                    msg.content = result->error;
                    msg.is_error = true;
                } else {
                    msg.content += "\n\n*[Error: " + result->error + "]*";
                }
            } else if (result->cancelled && msg.content.empty()) {
                msg.content = "*[Generation stopped]*";
            }
        }

        // 1. Handle "open notepad and write code for <topic>" completion!
        std::string spoken_reply = msg.content;
        if (pending_notepad_code_) {
            pending_notepad_code_ = false;
            if (!msg.is_error && (!result || !result->cancelled) && !msg.content.empty()) {
                auto [code, ext] = actions::extract_code_and_ext(msg.content, pending_notepad_topic_);
                actions::ActionRequest np;
                np.action = "open_notepad_write";
                np.target = ext;
                np.content = code;
                np.valid = true;
                auto act_res = actions::execute_action(np, notify_hwnd_);
                msg.content += "\n\n" + std::string(act_res.ok ? "**PC Action:** " : "**PC Action Failed:** ") + act_res.summary;
                spoken_reply = act_res.ok ? "Done! I wrote the code and opened it in Notepad." : act_res.summary;
            }
            pending_notepad_topic_.clear();
        }
        // 2. Execute single or multi-step LLM-requested PC actions
        else if (!msg.is_error && settings_.pc_actions_enabled) {
            auto reqs = actions::parse_actions_from_llm(msg.content);
            if (!reqs.empty()) {
                std::string combined;
                std::string speech_sum;
                for (size_t i = 0; i < reqs.size(); ++i) {
                    const auto& r = reqs[i];
                    if (r.action == "remember" || r.action == "list_memories" ||
                        r.action == "forget" || r.action == "clear_memories") {
                        std::string ms = handle_memory_action(r.action, r.target);
                        if (!combined.empty()) combined += "\n";
                        combined += "- **Memory:** " + ms;
                        if (!speech_sum.empty()) speech_sum += " ";
                        speech_sum += ms;
                    } else {
                        auto act_res = actions::execute_action(r, notify_hwnd_);
                        if (!combined.empty()) combined += "\n";
                        combined += (act_res.ok ? "- **Done:** " : "- **Failed:** ") + act_res.summary;
                        if (!speech_sum.empty()) speech_sum += " ";
                        speech_sum += act_res.summary;
                    }
                }
                msg.content = "**PC Actions Executed:**\n" + combined;
                spoken_reply = speech_sum;
            }
        }

        // Persist final message once to SQLite (saves HDD writes & RAM)
        if (!msg.is_error && !msg.content.empty() && active_conv_id_ > 0) {
            msg.tokens_est = estimate_tokens(msg.content);
            msg.id = db_.add_message(active_conv_id_, Role::Assistant, msg.content, msg.tokens_est);
            refresh_conversations(last_search_);
        }
        bool should_speak = !msg.is_error && (settings_.voice_tts_enabled || live_voice_mode_) &&
                            !spoken_reply.empty() && (!result || !result->cancelled);
        if (should_speak) {
            voice_.speak(spoken_reply, live_voice_mode_);
        } else if (live_voice_mode_ && (!result || !result->cancelled)) {
            voice_.start_listening();
        }
        ++messages_version_;
    }

    delete result;
}

void AppState::stop_streaming() {
    ai_.stop();
    voice_.stop_speaking();
}

void AppState::toggle_voice_listening() {
    if (voice_.is_listening()) {
        voice_.stop_listening();
    } else {
        if (ai_.is_streaming()) ai_.stop();
        voice_.start_listening();
    }
}

void AppState::toggle_live_voice() {
    live_voice_mode_ = !live_voice_mode_;
    if (live_voice_mode_) {
        if (ai_.is_streaming()) ai_.stop();
        voice_.stop_speaking();
        voice_.start_listening();
    } else {
        voice_.stop_listening();
        voice_.stop_speaking();
    }
}

void AppState::on_tts_finished() {
    // Auto-re-open microphone in continuous Live Voice Mode once Sonia finishes speaking!
    if (live_voice_mode_ && !ai_.is_streaming() && !voice_.is_listening() && !voice_.is_speaking()) {
        voice_.start_listening();
    }
}

void AppState::stop_speaking() {
    voice_.stop_speaking();
}

void AppState::test_connection(ProviderType provider, const ProviderConfig& cfg) {
    HWND target = notify_hwnd_;
    ai_.test_connection_async(provider, cfg, [target](bool ok, const std::string& msg) {
        if (target) {
            auto* s = new std::string(msg);
            PostMessageW(target, WM_APP_TEST_RESULT, ok ? 1 : 0, reinterpret_cast<LPARAM>(s));
        }
    });
}

void AppState::trim_memory() {
    db_.shrink_memory();
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
}

bool AppState::tick_scheduler_and_care() {
    if (ai_.is_streaming() || voice_.is_listening()) return false;
    int64_t now_ts = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    bool changed = false;

    auto post_siku_note = [&](const std::string& display, const std::string& spoken) {
        if (active_conv_id_ <= 0) {
            active_conv_id_ = db_.create_conversation("Siku Care & Timers", active_provider_name(), active_model_name());
        }
        int tok = estimate_tokens(display);
        ChatMessage am;
        am.id = db_.add_message(active_conv_id_, Role::Assistant, display, tok);
        am.conversation_id = active_conv_id_;
        am.role = Role::Assistant;
        am.content = display;
        am.tokens_est = tok;
        messages_.push_back(std::move(am));
        refresh_conversations(last_search_);
        ++messages_version_;
        changed = true;
        if (settings_.voice_tts_enabled && !spoken.empty() && !voice_.is_speaking()) {
            voice_.speak(spoken, live_voice_mode_);
        }
        if (notify_hwnd_ && (IsIconic(notify_hwnd_) || GetForegroundWindow() != notify_hwnd_)) {
            FlashWindow(notify_hwnd_, TRUE);
        }
    };

    // 1. Fire any due scheduled reminders or PC actions
    auto due = db_.pop_due_schedules(now_ts);
    if (!due.empty()) {
        schedule_count_ = static_cast<int>(db_.list_schedules(50).size());
        for (const auto& item : due) {
            if (item.kind == "reminder") {
                std::string spoken = "Reminder: " + item.target;
                post_siku_note("**Reminder:** " + item.target, spoken);
            } else {
                auto req = actions::match_fast_action(item.target);
                if (req.valid) {
                    // User already confirmed destructive actions when scheduling them
                    req.requires_confirm = false;
                    auto res = actions::execute_action(req, notify_hwnd_);
                    post_siku_note("**Scheduled Action:** " + res.summary, res.summary);
                }
            }
        }
    }

    // 2. Check proactive greetings & break reminders once per minute
    if (settings_.proactive_care_enabled && (now_ts - last_care_check_ts_ >= 60)) {
        last_care_check_ts_ = now_ts;
        std::time_t raw = static_cast<std::time_t>(now_ts);
        std::tm local_tm{};
        localtime_s(&local_tm, &raw);
        int session_mins = static_cast<int>((now_ts - session_start_ts_) / 60);
        std::string msg = care_.check(local_tm, session_mins);
        if (!msg.empty()) {
            post_siku_note("**Siku:** " + msg, msg);
        }
    }

    return changed;
}

std::string AppState::handle_memory_action(const std::string& action, const std::string& target) {
    if (action == "remember") {
        std::string clean = trim_copy(target);
        if (clean.empty()) return "Tell me what you want me to remember.";
        db_.add_memory(clean);
        memory_count_ = static_cast<int>(db_.list_memories(100).size());
        return "Got it! I'll remember: " + clean;
    }
    if (action == "list_memories") {
        auto list = db_.list_memories(30);
        memory_count_ = static_cast<int>(list.size());
        if (list.empty()) return "I don't have any saved memories yet. Say 'remember that...' to teach me!";
        std::string out = "I remember " + std::to_string(list.size()) + " thing" + (list.size() > 1 ? "s:\n" : ":\n");
        for (const auto& m : list) {
            out += "- " + m.content + "\n";
        }
        return trim_copy(out);
    }
    if (action == "forget") {
        int del = db_.delete_memories_matching(target);
        memory_count_ = static_cast<int>(db_.list_memories(100).size());
        if (del > 0) return "Forgot " + std::to_string(del) + " memor" + (del > 1 ? "ies" : "y") + " matching \"" + target + "\".";
        return "No saved memory matched \"" + target + "\".";
    }
    if (action == "clear_memories") {
        db_.clear_memories();
        memory_count_ = 0;
        return "Cleared all saved memories.";
    }
    return "Unknown memory action.";
}

std::string AppState::build_memory_context() {
    auto list = db_.list_memories(25);
    if (list.empty()) return {};
    std::string out = "\n\n[SIKU MEMORY — facts remembered about the user]\n";
    for (const auto& m : list) {
        out += "- " + m.content + "\n";
    }
    return out;
}

} // namespace zephyr
