#pragma once
#include <cstdint>
#include <ctime>
#include <string>
#include <string_view>

namespace zephyr::sched {

enum class CommandKind {
    None,
    AddReminder,
    AddAction,
    List,
    CancelId,
    CancelKeyword,
    CancelAll
};

struct ScheduleCommand {
    CommandKind kind = CommandKind::None;
    int64_t delay_seconds = 0;
    int64_t cancel_id = 0;
    std::string payload; // reminder text, action phrase, or cancel keyword
    bool valid() const { return kind != CommandKind::None; }
};

// Parses natural durations like "5 min", "10 minutes", "2 hr", "1 hour 30 min", "45 sec"
int64_t parse_duration_seconds(std::string_view text);

// Formats a duration cleanly for humans & TTS (e.g. "5 min", "1 hr 30 min", "45 sec")
std::string format_duration(int64_t seconds);

// Matches scheduling, reminder, list, and cancel commands in natural English.
ScheduleCommand parse_schedule_command(std::string_view user_text);

// Proactive Care & Greeting Companion:
// Emits warm, non-spammy greetings (morning, lunch, evening, dinner, late-night)
// and continuous-work break reminders (water/stretch at 90 min, rest at 2h+ intervals).
class CareCompanion {
public:
    // Checks current local time and continuous session duration; returns empty string if nothing to say.
    std::string check(const std::tm& local_tm, int session_minutes);

    // Resets state (used in unit tests)
    void reset();

private:
    int last_day_ = -1;
    bool said_morning_ = false;
    bool said_lunch_ = false;
    bool said_evening_ = false;
    bool said_dinner_ = false;
    bool said_late_night_ = false;
    int last_break_bucket_ = 0; // 0=none, 1=90m, 2=120m, 3=180m, ...
};

} // namespace zephyr::sched
