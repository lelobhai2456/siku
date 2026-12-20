#include "storage/database.h"
#include "app/utf.h"
#include <winsqlite3.h>
#include <chrono>

namespace zephyr {

namespace {

int64_t unix_now() {
    using namespace std::chrono;
    return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
}

std::string col_text(sqlite3_stmt* stmt, int col) {
    const unsigned char* p = sqlite3_column_text(stmt, col);
    int n = sqlite3_column_bytes(stmt, col);
    if (!p || n <= 0) return {};
    return std::string(reinterpret_cast<const char*>(p), static_cast<size_t>(n));
}

std::string escape_like(std::string_view q) {
    std::string out;
    out.reserve(q.size() + 4);
    out.push_back('%');
    for (char c : q) {
        if (c == '%' || c == '_' || c == '\\') out.push_back('\\');
        out.push_back(c);
    }
    out.push_back('%');
    return out;
}

} // namespace

Database::~Database() {
    close();
}

bool Database::open(const std::wstring& path) {
    close();
    std::string utf8_path = wide_to_utf8(path);
    int rc = sqlite3_open_v2(utf8_path.c_str(), &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr);
    if (rc != SQLITE_OK) {
        last_error_ = db_ ? sqlite3_errmsg(db_) : "Failed to open SQLite database";
        close();
        return false;
    }

    // Tuned specifically for low-RAM (2 GB) PCs & HDD friendliness
    exec("PRAGMA journal_mode = WAL;");
    exec("PRAGMA synchronous = NORMAL;");
    exec("PRAGMA cache_size = -1024;"); // 1 MB hard cap on page cache
    exec("PRAGMA temp_store = FILE;");  // avoid RAM spikes on large queries
    exec("PRAGMA foreign_keys = ON;");
    exec("PRAGMA busy_timeout = 3000;");

    return init_schema();
}

void Database::close() {
    if (db_) {
        sqlite3_close_v2(db_);
        db_ = nullptr;
    }
}

bool Database::exec(const char* sql) {
    if (!db_) return false;
    char* err = nullptr;
    int rc = sqlite3_exec(db_, sql, nullptr, nullptr, &err);
    if (rc != SQLITE_OK) {
        last_error_ = err ? err : sqlite3_errmsg(db_);
        sqlite3_free(err);
        return false;
    }
    return true;
}

bool Database::init_schema() {
    const char* ddl = R"SQL(
        CREATE TABLE IF NOT EXISTS conversations (
            id         INTEGER PRIMARY KEY AUTOINCREMENT,
            title      TEXT NOT NULL,
            provider   TEXT NOT NULL DEFAULT '',
            model      TEXT NOT NULL DEFAULT '',
            created_at INTEGER NOT NULL,
            updated_at INTEGER NOT NULL
        );
        CREATE TABLE IF NOT EXISTS messages (
            id              INTEGER PRIMARY KEY AUTOINCREMENT,
            conversation_id INTEGER NOT NULL,
            role            TEXT NOT NULL,
            content         TEXT NOT NULL,
            created_at      INTEGER NOT NULL,
            tokens_est      INTEGER NOT NULL DEFAULT 0,
            FOREIGN KEY(conversation_id) REFERENCES conversations(id) ON DELETE CASCADE
        );
        CREATE INDEX IF NOT EXISTS idx_conv_updated ON conversations(updated_at DESC);
        CREATE INDEX IF NOT EXISTS idx_msg_conv_id  ON messages(conversation_id, id);
        CREATE TABLE IF NOT EXISTS memories (
            id         INTEGER PRIMARY KEY AUTOINCREMENT,
            content    TEXT NOT NULL UNIQUE,
            created_at INTEGER NOT NULL
        );
        CREATE TABLE IF NOT EXISTS schedules (
            id         INTEGER PRIMARY KEY AUTOINCREMENT,
            kind       TEXT NOT NULL,
            action     TEXT NOT NULL,
            target     TEXT NOT NULL DEFAULT '',
            label      TEXT NOT NULL DEFAULT '',
            trigger_at INTEGER NOT NULL,
            created_at INTEGER NOT NULL
        );
        CREATE INDEX IF NOT EXISTS idx_sched_trigger ON schedules(trigger_at ASC);
    )SQL";
    return exec(ddl);
}

int64_t Database::create_conversation(const std::string& title, const std::string& provider, const std::string& model) {
    if (!db_) return 0;
    const char* sql = "INSERT INTO conversations (title, provider, model, created_at, updated_at) VALUES (?, ?, ?, ?, ?);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return 0;
    int64_t now = unix_now();
    sqlite3_bind_text(stmt, 1, title.data(), static_cast<int>(title.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, provider.data(), static_cast<int>(provider.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, model.data(), static_cast<int>(model.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 4, now);
    sqlite3_bind_int64(stmt, 5, now);

    int64_t id = 0;
    if (sqlite3_step(stmt) == SQLITE_DONE) {
        id = sqlite3_last_insert_rowid(db_);
    } else {
        last_error_ = sqlite3_errmsg(db_);
    }
    sqlite3_finalize(stmt);
    return id;
}

bool Database::rename_conversation(int64_t conv_id, const std::string& new_title) {
    if (!db_ || conv_id <= 0) return false;
    const char* sql = "UPDATE conversations SET title = ?, updated_at = ? WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, new_title.data(), static_cast<int>(new_title.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, unix_now());
    sqlite3_bind_int64(stmt, 3, conv_id);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

bool Database::delete_conversation(int64_t conv_id) {
    if (!db_ || conv_id <= 0) return false;
    const char* sql = "DELETE FROM conversations WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(stmt, 1, conv_id);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

std::vector<ConversationSummary> Database::list_conversations(int limit) {
    std::vector<ConversationSummary> out;
    if (!db_) return out;
    const char* sql = R"SQL(
        SELECT c.id, c.title, c.provider, c.model, c.created_at, c.updated_at,
               (SELECT COUNT(*) FROM messages m WHERE m.conversation_id = c.id)
        FROM conversations c
        ORDER BY c.updated_at DESC, c.id DESC
        LIMIT ?;
    )SQL";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int(stmt, 1, limit);
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        ConversationSummary cs;
        cs.id = sqlite3_column_int64(stmt, 0);
        cs.title = col_text(stmt, 1);
        cs.provider = col_text(stmt, 2);
        cs.model = col_text(stmt, 3);
        cs.created_at = sqlite3_column_int64(stmt, 4);
        cs.updated_at = sqlite3_column_int64(stmt, 5);
        cs.message_count = sqlite3_column_int(stmt, 6);
        out.push_back(std::move(cs));
    }
    sqlite3_finalize(stmt);
    return out;
}

std::vector<ConversationSummary> Database::search_conversations(const std::string& query, int limit) {
    if (trim_copy(query).empty()) return list_conversations(limit);
    std::vector<ConversationSummary> out;
    if (!db_) return out;

    const char* sql = R"SQL(
        SELECT DISTINCT c.id, c.title, c.provider, c.model, c.created_at, c.updated_at,
               (SELECT COUNT(*) FROM messages m2 WHERE m2.conversation_id = c.id)
        FROM conversations c
        LEFT JOIN messages m ON m.conversation_id = c.id
        WHERE c.title LIKE ? ESCAPE '\' OR m.content LIKE ? ESCAPE '\'
        ORDER BY c.updated_at DESC, c.id DESC
        LIMIT ?;
    )SQL";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return out;
    std::string pattern = escape_like(query);
    sqlite3_bind_text(stmt, 1, pattern.data(), static_cast<int>(pattern.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, pattern.data(), static_cast<int>(pattern.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 3, limit);
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        ConversationSummary cs;
        cs.id = sqlite3_column_int64(stmt, 0);
        cs.title = col_text(stmt, 1);
        cs.provider = col_text(stmt, 2);
        cs.model = col_text(stmt, 3);
        cs.created_at = sqlite3_column_int64(stmt, 4);
        cs.updated_at = sqlite3_column_int64(stmt, 5);
        cs.message_count = sqlite3_column_int(stmt, 6);
        out.push_back(std::move(cs));
    }
    sqlite3_finalize(stmt);
    return out;
}

int64_t Database::add_message(int64_t conv_id, Role role, const std::string& content, int tokens_est) {
    if (!db_ || conv_id <= 0) return 0;
    const char* sql = "INSERT INTO messages (conversation_id, role, content, created_at, tokens_est) VALUES (?, ?, ?, ?, ?);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return 0;
    int64_t now = unix_now();
    const char* r = role_to_string(role);
    if (tokens_est <= 0) tokens_est = estimate_tokens(content);

    sqlite3_bind_int64(stmt, 1, conv_id);
    sqlite3_bind_text(stmt, 2, r, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 3, content.data(), static_cast<int>(content.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 4, now);
    sqlite3_bind_int(stmt, 5, tokens_est);

    int64_t id = 0;
    if (sqlite3_step(stmt) == SQLITE_DONE) {
        id = sqlite3_last_insert_rowid(db_);
        // Touch conversation timestamp
        sqlite3_stmt* upd = nullptr;
        if (sqlite3_prepare_v2(db_, "UPDATE conversations SET updated_at = ? WHERE id = ?;", -1, &upd, nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(upd, 1, now);
            sqlite3_bind_int64(upd, 2, conv_id);
            sqlite3_step(upd);
            sqlite3_finalize(upd);
        }
    } else {
        last_error_ = sqlite3_errmsg(db_);
    }
    sqlite3_finalize(stmt);
    return id;
}

bool Database::update_message(int64_t msg_id, const std::string& content, int tokens_est) {
    if (!db_ || msg_id <= 0) return false;
    const char* sql = "UPDATE messages SET content = ?, tokens_est = ? WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    if (tokens_est <= 0) tokens_est = estimate_tokens(content);
    sqlite3_bind_text(stmt, 1, content.data(), static_cast<int>(content.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 2, tokens_est);
    sqlite3_bind_int64(stmt, 3, msg_id);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

bool Database::delete_messages_from(int64_t conv_id, int64_t min_msg_id) {
    if (!db_ || conv_id <= 0) return false;
    const char* sql = "DELETE FROM messages WHERE conversation_id = ? AND id >= ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(stmt, 1, conv_id);
    sqlite3_bind_int64(stmt, 2, min_msg_id);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

std::vector<ChatMessage> Database::get_messages(int64_t conv_id, int limit, int64_t before_id) {
    std::vector<ChatMessage> out;
    if (!db_ || conv_id <= 0) return out;

    const char* sql = before_id > 0
        ? "SELECT id, conversation_id, role, content, created_at, tokens_est FROM messages WHERE conversation_id = ? AND id < ? ORDER BY id DESC LIMIT ?;"
        : "SELECT id, conversation_id, role, content, created_at, tokens_est FROM messages WHERE conversation_id = ? ORDER BY id DESC LIMIT ?;";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int64(stmt, 1, conv_id);
    if (before_id > 0) {
        sqlite3_bind_int64(stmt, 2, before_id);
        sqlite3_bind_int(stmt, 3, limit);
    } else {
        sqlite3_bind_int(stmt, 2, limit);
    }

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        ChatMessage m;
        m.id = sqlite3_column_int64(stmt, 0);
        m.conversation_id = sqlite3_column_int64(stmt, 1);
        m.role = role_from_string(col_text(stmt, 2));
        m.content = col_text(stmt, 3);
        m.created_at = sqlite3_column_int64(stmt, 4);
        m.tokens_est = sqlite3_column_int(stmt, 5);
        out.push_back(std::move(m));
    }
    sqlite3_finalize(stmt);
    std::reverse(out.begin(), out.end());
    return out;
}

int Database::get_message_count(int64_t conv_id) {
    if (!db_ || conv_id <= 0) return 0;
    const char* sql = "SELECT COUNT(*) FROM messages WHERE conversation_id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return 0;
    sqlite3_bind_int64(stmt, 1, conv_id);
    int count = 0;
    if (sqlite3_step(stmt) == SQLITE_ROW) count = sqlite3_column_int(stmt, 0);
    sqlite3_finalize(stmt);
    return count;
}

void Database::shrink_memory() {
    if (db_) {
        sqlite3_db_release_memory(db_);
    }
}

int64_t Database::add_memory(const std::string& content) {
    if (!db_) return 0;
    std::string clean = trim_copy(content);
    if (clean.empty()) return 0;
    const char* sql = "INSERT OR IGNORE INTO memories (content, created_at) VALUES (?, ?);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return 0;
    sqlite3_bind_text(stmt, 1, clean.data(), static_cast<int>(clean.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, unix_now());
    int64_t id = 0;
    if (sqlite3_step(stmt) == SQLITE_DONE) {
        id = sqlite3_last_insert_rowid(db_);
    }
    sqlite3_finalize(stmt);
    return id;
}

std::vector<Database::MemoryEntry> Database::list_memories(int limit) {
    std::vector<MemoryEntry> out;
    if (!db_) return out;
    const char* sql = "SELECT id, content, created_at FROM memories ORDER BY id DESC LIMIT ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int(stmt, 1, limit);
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        MemoryEntry e;
        e.id = sqlite3_column_int64(stmt, 0);
        e.content = col_text(stmt, 1);
        e.created_at = sqlite3_column_int64(stmt, 2);
        out.push_back(std::move(e));
    }
    sqlite3_finalize(stmt);
    std::reverse(out.begin(), out.end());
    return out;
}

int Database::delete_memories_matching(const std::string& keyword) {
    if (!db_) return 0;
    std::string clean = trim_copy(keyword);
    if (clean.empty()) return 0;
    const char* sql = "DELETE FROM memories WHERE content LIKE ? ESCAPE '\\';";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return 0;
    std::string pat = escape_like(clean);
    sqlite3_bind_text(stmt, 1, pat.data(), static_cast<int>(pat.size()), SQLITE_TRANSIENT);
    int deleted = 0;
    if (sqlite3_step(stmt) == SQLITE_DONE) {
        deleted = sqlite3_changes(db_);
    }
    sqlite3_finalize(stmt);
    return deleted;
}

bool Database::clear_memories() {
    return exec("DELETE FROM memories;");
}

int64_t Database::add_schedule(const std::string& kind, const std::string& action, const std::string& target, const std::string& label, int64_t trigger_at) {
    if (!db_) return 0;
    const char* sql = "INSERT INTO schedules (kind, action, target, label, trigger_at, created_at) VALUES (?, ?, ?, ?, ?, ?);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return 0;
    sqlite3_bind_text(stmt, 1, kind.data(), static_cast<int>(kind.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, action.data(), static_cast<int>(action.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, target.data(), static_cast<int>(target.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, label.data(), static_cast<int>(label.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 5, trigger_at);
    sqlite3_bind_int64(stmt, 6, unix_now());
    int64_t id = 0;
    if (sqlite3_step(stmt) == SQLITE_DONE) id = sqlite3_last_insert_rowid(db_);
    sqlite3_finalize(stmt);
    return id;
}

std::vector<Database::ScheduleEntry> Database::list_schedules(int limit) {
    std::vector<ScheduleEntry> out;
    if (!db_) return out;
    const char* sql = "SELECT id, kind, action, target, label, trigger_at, created_at FROM schedules ORDER BY trigger_at ASC LIMIT ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int(stmt, 1, limit);
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        ScheduleEntry e;
        e.id = sqlite3_column_int64(stmt, 0);
        e.kind = col_text(stmt, 1);
        e.action = col_text(stmt, 2);
        e.target = col_text(stmt, 3);
        e.label = col_text(stmt, 4);
        e.trigger_at = sqlite3_column_int64(stmt, 5);
        e.created_at = sqlite3_column_int64(stmt, 6);
        out.push_back(std::move(e));
    }
    sqlite3_finalize(stmt);
    return out;
}

std::vector<Database::ScheduleEntry> Database::pop_due_schedules(int64_t now_ts) {
    std::vector<ScheduleEntry> due;
    if (!db_) return due;
    const char* sql = "SELECT id, kind, action, target, label, trigger_at, created_at FROM schedules WHERE trigger_at <= ? ORDER BY trigger_at ASC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return due;
    sqlite3_bind_int64(stmt, 1, now_ts);
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        ScheduleEntry e;
        e.id = sqlite3_column_int64(stmt, 0);
        e.kind = col_text(stmt, 1);
        e.action = col_text(stmt, 2);
        e.target = col_text(stmt, 3);
        e.label = col_text(stmt, 4);
        e.trigger_at = sqlite3_column_int64(stmt, 5);
        e.created_at = sqlite3_column_int64(stmt, 6);
        due.push_back(std::move(e));
    }
    sqlite3_finalize(stmt);

    for (const auto& e : due) {
        delete_schedule(e.id);
    }
    return due;
}

bool Database::delete_schedule(int64_t id) {
    if (!db_ || id <= 0) return false;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "DELETE FROM schedules WHERE id = ?;", -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(stmt, 1, id);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

int Database::cancel_schedules_matching(const std::string& keyword) {
    if (!db_) return 0;
    std::string clean = trim_copy(keyword);
    if (clean.empty()) return 0;
    const char* sql = "DELETE FROM schedules WHERE action LIKE ? ESCAPE '\\' OR label LIKE ? ESCAPE '\\' OR target LIKE ? ESCAPE '\\';";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return 0;
    std::string pat = escape_like(clean);
    sqlite3_bind_text(stmt, 1, pat.data(), static_cast<int>(pat.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, pat.data(), static_cast<int>(pat.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, pat.data(), static_cast<int>(pat.size()), SQLITE_TRANSIENT);
    int del = 0;
    if (sqlite3_step(stmt) == SQLITE_DONE) del = sqlite3_changes(db_);
    sqlite3_finalize(stmt);
    return del;
}

bool Database::clear_schedules() {
    return exec("DELETE FROM schedules;");
}

} // namespace zephyr
