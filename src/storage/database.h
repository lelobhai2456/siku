#pragma once
#include "app/types.h"
#include <string>
#include <vector>

struct sqlite3;

namespace zephyr {

class Database {
public:
    Database() = default;
    ~Database();

    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    bool open(const std::wstring& path);
    void close();
    bool is_open() const { return db_ != nullptr; }

    // Conversations (metadata only - lightweight for sidebar)
    int64_t create_conversation(const std::string& title, const std::string& provider, const std::string& model);
    bool rename_conversation(int64_t conv_id, const std::string& new_title);
    bool delete_conversation(int64_t conv_id);
    std::vector<ConversationSummary> list_conversations(int limit = 200);
    std::vector<ConversationSummary> search_conversations(const std::string& query, int limit = 100);

    // Messages (lazy loaded per active conversation)
    int64_t add_message(int64_t conv_id, Role role, const std::string& content, int tokens_est = 0);
    bool update_message(int64_t msg_id, const std::string& content, int tokens_est = 0);
    bool delete_messages_from(int64_t conv_id, int64_t min_msg_id);
    std::vector<ChatMessage> get_messages(int64_t conv_id, int limit = 200, int64_t before_id = 0);
    int get_message_count(int64_t conv_id);

    // Maintenance: releases SQLite page cache memory
    void shrink_memory();

    // Persistent AI Memory (facts, preferences, user info remembered across chats)
    struct MemoryEntry {
        int64_t id = 0;
        std::string content;
        int64_t created_at = 0;
    };
    int64_t add_memory(const std::string& content);
    std::vector<MemoryEntry> list_memories(int limit = 50);
    int delete_memories_matching(const std::string& keyword);
    bool clear_memories();

    // Persistent task/reminder scheduler
    struct ScheduleEntry {
        int64_t id = 0;
        std::string kind;      // "reminder" or "action"
        std::string action;    // e.g. "shutdown", "open_app", "reminder"
        std::string target;    // command target or reminder text
        std::string label;     // human description
        int64_t trigger_at = 0;
        int64_t created_at = 0;
    };
    int64_t add_schedule(const std::string& kind, const std::string& action, const std::string& target, const std::string& label, int64_t trigger_at);
    std::vector<ScheduleEntry> list_schedules(int limit = 50);
    std::vector<ScheduleEntry> pop_due_schedules(int64_t now_ts);
    bool delete_schedule(int64_t id);
    int cancel_schedules_matching(const std::string& keyword);
    bool clear_schedules();

    const std::string& last_error() const { return last_error_; }

private:
    bool init_schema();
    bool exec(const char* sql);

    sqlite3* db_ = nullptr;
    std::string last_error_;
};

} // namespace zephyr
