#include "ai/scheduler.h"
#include "app/utf.h"
#include <algorithm>
#include <cctype>
#include <cstdio>

namespace zephyr::sched {

namespace {

bool starts_with(std::string_view s, std::string_view p) {
    return s.size() >= p.size() && s.substr(0, p.size()) == p;
}

std::string strip_polite(std::string lower) {
    static const char* kPrefixes[] = {
        "hey siku", "ok siku", "okay siku", "hi siku", "siku",
        "please", "can you", "could you", "kindly", "would you"
    };
    bool changed = true;
    while (changed) {
        changed = false;
        for (const char* p : kPrefixes) {
            std::string_view pv(p);
            if (starts_with(lower, pv)) {
                size_t n = pv.size();
                if (n < lower.size() && (lower[n] == ' ' || lower[n] == ',')) {
                    while (n < lower.size() && (lower[n] == ' ' || lower[n] == ',')) ++n;
                    lower.erase(0, n);
                    lower = trim_copy(lower);
                    changed = true;
                }
            }
        }
    }
    while (!lower.empty() && (lower.back() == '.' || lower.back() == '!' || lower.back() == '?')) {
        lower.pop_back();
    }
    return trim_copy(lower);
}

bool is_time_unit(std::string_view tok, int64_t& mult) {
    if (tok == "s" || tok == "sec" || tok == "secs" || tok == "second" || tok == "seconds") { mult = 1; return true; }
    if (tok == "m" || tok == "min" || tok == "mins" || tok == "minute" || tok == "minutes") { mult = 60; return true; }
    if (tok == "h" || tok == "hr"  || tok == "hrs"  || tok == "hour"   || tok == "hours")   { mult = 3600; return true; }
    return false;
}

// Finds "<after|in> <duration>" inside s; returns true and fills delay + left/right parts around it.
bool extract_after_duration(
    const std::string& clean,
    int64_t& delay_sec,
    std::string& before,
    std::string& after_tail
) {
    for (const char* kw : { " after ", " in " }) {
        size_t pos = clean.find(kw);
        if (pos == std::string::npos) continue;
        std::string_view rest = std::string_view(clean).substr(pos + std::strlen(kw));
        size_t i = 0;
        int64_t total = 0;
        size_t consumed_end = 0;

        while (i < rest.size()) {
            while (i < rest.size() && (rest[i] == ' ' || rest[i] == ',')) ++i;
            if (i >= rest.size() || !std::isdigit(static_cast<unsigned char>(rest[i]))) break;
            size_t num_start = i;
            while (i < rest.size() && std::isdigit(static_cast<unsigned char>(rest[i]))) ++i;
            int64_t num = 0;
            try { num = std::stoll(std::string(rest.substr(num_start, i - num_start))); } catch (...) { break; }

            while (i < rest.size() && rest[i] == ' ') ++i;
            size_t u_start = i;
            while (i < rest.size() && std::isalpha(static_cast<unsigned char>(rest[i]))) ++i;
            std::string_view unit = rest.substr(u_start, i - u_start);
            int64_t mult = 0;
            if (!is_time_unit(unit, mult)) break;
            total += num * mult;
            consumed_end = i;
        }

        if (total > 0) {
            delay_sec = total;
            before = trim_copy(std::string_view(clean).substr(0, pos));
            after_tail = trim_copy(rest.substr(consumed_end));
            return true;
        }
    }
    return false;
}

} // namespace

int64_t parse_duration_seconds(std::string_view text) {
    std::string l = to_lower_ascii(trim_copy(text));
    int64_t total = 0;
    size_t i = 0;
    while (i < l.size()) {
        while (i < l.size() && !std::isdigit(static_cast<unsigned char>(l[i]))) ++i;
        if (i >= l.size()) break;
        size_t ns = i;
        while (i < l.size() && std::isdigit(static_cast<unsigned char>(l[i]))) ++i;
        int64_t num = 0;
        try { num = std::stoll(l.substr(ns, i - ns)); } catch (...) { break; }
        while (i < l.size() && l[i] == ' ') ++i;
        size_t us = i;
        while (i < l.size() && std::isalpha(static_cast<unsigned char>(l[i]))) ++i;
        int64_t mult = 0;
        if (is_time_unit(std::string_view(l).substr(us, i - us), mult)) {
            total += num * mult;
        }
    }
    return total;
}

std::string format_duration(int64_t seconds) {
    if (seconds < 0) seconds = 0;
    if (seconds < 60) return std::to_string(seconds) + " sec";
    int64_t hrs = seconds / 3600;
    int64_t mins = (seconds % 3600) / 60;
    int64_t secs = seconds % 60;
    std::string out;
    if (hrs > 0) out += std::to_string(hrs) + " hr";
    if (mins > 0) {
        if (!out.empty()) out += " ";
        out += std::to_string(mins) + " min";
    }
    if (secs > 0 && hrs == 0) {
        if (!out.empty()) out += " ";
        out += std::to_string(secs) + " sec";
    }
    return out.empty() ? "0 sec" : out;
}

ScheduleCommand parse_schedule_command(std::string_view user_text) {
    ScheduleCommand cmd;
    std::string clean = strip_polite(to_lower_ascii(trim_copy(user_text)));
    if (clean.empty()) return cmd;

    // 1. List schedules / reminders / timers
    if (clean == "list schedules" || clean == "show schedules" || clean == "my schedules" ||
        clean == "list reminders" || clean == "show reminders" || clean == "my reminders" ||
        clean == "list timers" || clean == "show timers" || clean == "my timers" ||
        clean == "what is scheduled") {
        cmd.kind = CommandKind::List;
        return cmd;
    }

    // 2. Cancel all / id / keyword
    if (clean == "cancel all schedules" || clean == "cancel all reminders" ||
        clean == "cancel all timers" || clean == "clear schedules" || clean == "clear reminders") {
        cmd.kind = CommandKind::CancelAll;
        return cmd;
    }
    for (const char* p : { "cancel schedule ", "cancel reminder ", "cancel timer ", "delete schedule ", "delete reminder " }) {
        if (starts_with(clean, p)) {
            std::string rest = trim_copy(clean.substr(std::strlen(p)));
            if (!rest.empty() && std::all_of(rest.begin(), rest.end(), [](unsigned char c) { return std::isdigit(c); })) {
                try { cmd.cancel_id = std::stoll(rest); } catch (...) {}
                if (cmd.cancel_id > 0) {
                    cmd.kind = CommandKind::CancelId;
                    return cmd;
                }
            }
            if (!rest.empty()) {
                cmd.kind = CommandKind::CancelKeyword;
                cmd.payload = rest;
                return cmd;
            }
        }
    }
    if (clean == "cancel shutdown" || clean == "abort shutdown" || clean == "stop shutdown") {
        cmd.kind = CommandKind::CancelKeyword;
        cmd.payload = "shutdown";
        return cmd;
    }
    if (clean == "cancel restart" || clean == "abort restart") {
        cmd.kind = CommandKind::CancelKeyword;
        cmd.payload = "restart";
        return cmd;
    }
    if (clean == "cancel sleep") {
        cmd.kind = CommandKind::CancelKeyword;
        cmd.payload = "sleep";
        return cmd;
    }

    // 3. Natural "remind me after/in <dur> to <msg>" OR "<action> after/in <dur>"
    int64_t delay = 0;
    std::string before, tail;
    if (extract_after_duration(clean, delay, before, tail)) {
        if (starts_with(before, "remind me to ") && tail.empty()) {
            // e.g. "remind me to check tea after 2 min"
            cmd.kind = CommandKind::AddReminder;
            cmd.delay_seconds = delay;
            cmd.payload = trim_copy(before.substr(13));
            return cmd;
        }
        if (starts_with(before, "remind me") || starts_with(before, "set reminder") || starts_with(before, "set a reminder") ||
            starts_with(before, "set timer") || starts_with(before, "set a timer") || starts_with(before, "reminder")) {
            std::string msg = tail;
            if (starts_with(msg, "to ")) msg = trim_copy(msg.substr(3));
            else if (starts_with(msg, "for ")) msg = trim_copy(msg.substr(4));
            else if (starts_with(msg, "that ")) msg = trim_copy(msg.substr(5));
            if (msg.empty()) msg = "Time's up!";
            cmd.kind = CommandKind::AddReminder;
            cmd.delay_seconds = delay;
            cmd.payload = msg;
            return cmd;
        }
        // e.g. "shutdown after 5 min", "restart in 10 minutes", "open chrome after 1 min"
        if (starts_with(before, "schedule ")) before = trim_copy(before.substr(9));
        if (!before.empty()) {
            cmd.kind = CommandKind::AddAction;
            cmd.delay_seconds = delay;
            cmd.payload = before;
            return cmd;
        }
    }

    // 4. "remind me to <msg> in/after <dur>"
    if (starts_with(clean, "remind me to ")) {
        std::string rest = trim_copy(clean.substr(13));
        if (extract_after_duration(rest, delay, before, tail) && !before.empty()) {
            cmd.kind = CommandKind::AddReminder;
            cmd.delay_seconds = delay;
            cmd.payload = before;
            return cmd;
        }
    }

    return cmd;
}

void CareCompanion::reset() {
    last_day_ = -1;
    said_morning_ = false;
    said_lunch_ = false;
    said_evening_ = false;
    said_dinner_ = false;
    said_late_night_ = false;
    last_break_bucket_ = 0;
}

std::string CareCompanion::check(const std::tm& t, int session_minutes) {
    if (t.tm_yday != last_day_) {
        last_day_ = t.tm_yday;
        said_morning_ = false;
        said_lunch_ = false;
        said_evening_ = false;
        said_dinner_ = false;
        said_late_night_ = false;
    }

    int mins_of_day = t.tm_hour * 60 + t.tm_min;

    // 1. Time-of-day cozy greetings (once per period per day)
    if (!said_morning_ && mins_of_day >= 5 * 60 && mins_of_day < 12 * 60) {
        said_morning_ = true;
        return "Good morning! Hope you slept well. Let's make today cozy and productive!";
    }
    if (!said_lunch_ && mins_of_day >= 12 * 60 + 30 && mins_of_day < 14 * 60 + 30) {
        said_lunch_ = true;
        return "Hey! Have you had lunch yet? Don't skip meals while working!";
    }
    if (!said_evening_ && mins_of_day >= 17 * 60 && mins_of_day < 19 * 60 + 30) {
        said_evening_ = true;
        return "Good evening! How's your day going? Maybe grab a warm snack or some tea?";
    }
    if (!said_dinner_ && mins_of_day >= 20 * 60 && mins_of_day < 22 * 60 + 30) {
        said_dinner_ = true;
        return "Have you eaten dinner yet? Take a nice break and grab some food!";
    }
    if (!said_late_night_ && (mins_of_day >= 23 * 60 + 30 || mins_of_day < 3 * 60 + 30)) {
        said_late_night_ = true;
        return "It's getting really late... please wrap up soon and get some rest!";
    }

    // 2. Continuous active-work rest reminders (90 min stretch, then every 2h / 1h after)
    if (session_minutes >= 120) {
        int bucket = session_minutes / 60; // 2, 3, 4...
        if (bucket > last_break_bucket_) {
            last_break_bucket_ = bucket;
            return "You've been at it continuously for " + std::to_string(bucket) +
                   " hours! Please stand up, drink some water, and rest your eyes for 5 minutes.";
        }
    } else if (session_minutes >= 90 && last_break_bucket_ < 1) {
        last_break_bucket_ = 1;
        return "Quick check-in: you've been working for 90 minutes straight. Stretch your shoulders and sip some water!";
    }

    return {};
}

} // namespace zephyr::sched
