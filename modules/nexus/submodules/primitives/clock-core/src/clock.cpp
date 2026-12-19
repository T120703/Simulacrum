#include "nexus/clock/clock.hpp"

#include <chrono>
#include <ctime>

namespace simulacrum::nexus {
namespace {
int64_t floor_div(int64_t a, int64_t b) noexcept {
    int64_t q = a / b;
    int64_t r = a % b;
    if (r != 0 && ((r < 0) != (b < 0))) --q;
    return q;
}
int64_t civil_to_epoch_sec(int year, int month, int day, int hour, int minute, int second) noexcept {
    const int64_t y = static_cast<int64_t>(year) - (month <= 2 ? 1 : 0);
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const uint64_t yoe = static_cast<uint64_t>(y - era * 400);
    const uint64_t m = static_cast<uint64_t>(month);
    const uint64_t doy = (153u * (m > 2u ? m - 3u : m + 9u) + 2u) / 5u + static_cast<uint64_t>(day) - 1u;
    const uint64_t doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    const int64_t days = era * 146097 + static_cast<int64_t>(doe) - 719468;
    return days * 86400 + static_cast<int64_t>(hour) * 3600 + static_cast<int64_t>(minute) * 60 + second;
}
LocalCalendar calendar_from_fixed_offset(int64_t wall_ms, int offset) noexcept {
    const int64_t sec_utc = floor_div(wall_ms, 1000);
    const int64_t adj_sec = sec_utc + static_cast<int64_t>(offset);
    const int64_t days = floor_div(adj_sec, 86400);
    const int64_t sec_day = adj_sec - days * 86400;
    const int64_t z = days + 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const uint64_t doe = static_cast<uint64_t>(z - era * 146097);
    const uint64_t yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    const int64_t y = static_cast<int64_t>(yoe) + era * 400;
    const uint64_t doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    const uint64_t mp = (5u * doy + 2u) / 153u;
    const uint64_t d = doy - (153u * mp + 2u) / 5u + 1u;
    const uint64_t m = mp < 10u ? mp + 3u : mp - 9u;
    LocalCalendar cal;
    cal.year = static_cast<int>(y + (m <= 2u ? 1 : 0)); cal.month = static_cast<int>(m); cal.day = static_cast<int>(d);
    cal.hour = static_cast<int>(sec_day / 3600); cal.minute = static_cast<int>((sec_day % 3600) / 60); cal.second = static_cast<int>(sec_day % 60);
    cal.weekday = static_cast<int>(((days % 7) + 7 + 4) % 7); cal.utc_offset_sec = offset; cal.day_part = classify_day_part(cal.hour);
    return cal;
}
}
const char* day_part_name(DayPart part) noexcept {
    switch (part) { case DayPart::Night: return "night"; case DayPart::Dawn: return "dawn"; case DayPart::Morning: return "morning"; case DayPart::Afternoon: return "afternoon"; case DayPart::Evening: return "evening"; }
    return "night";
}
DayPart classify_day_part(int hour) noexcept {
    if (hour < 0) hour = 0;
    if (hour > 23) hour = 23;
    if (hour < 5) return DayPart::Night;
    if (hour < 7) return DayPart::Dawn;
    if (hour < 12) return DayPart::Morning;
    if (hour < 18) return DayPart::Afternoon;
    return DayPart::Evening;
}
const char* clock_event_kind_name(ClockEventKind kind) noexcept {
    switch (kind) { case ClockEventKind::Tick: return "tick"; case ClockEventKind::TimerFired: return "timer_fired"; case ClockEventKind::IdleReached: return "idle_reached"; case ClockEventKind::ActivityResumed: return "activity_resumed"; case ClockEventKind::DayPartChanged: return "daypart_changed"; }
    return "tick";
}
SystemClock::SystemClock(std::optional<int> fixed_utc_offset_sec) : fixed_utc_offset_sec_(fixed_utc_offset_sec) {}
ClockStamp SystemClock::now() const {
    using namespace std::chrono; return {duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count(), duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count()};
}
LocalCalendar SystemClock::local_calendar(int64_t wall_ms) const {
    if (fixed_utc_offset_sec_) return calendar_from_fixed_offset(wall_ms, *fixed_utc_offset_sec_);
    const int64_t sec_utc = floor_div(wall_ms, 1000); const std::time_t tt = static_cast<std::time_t>(sec_utc); std::tm tm_local{};
#if defined(_WIN32)
    localtime_s(&tm_local, &tt);
#else
    localtime_r(&tt, &tm_local);
#endif
    LocalCalendar cal; cal.year = tm_local.tm_year + 1900; cal.month = tm_local.tm_mon + 1; cal.day = tm_local.tm_mday;
    cal.hour = tm_local.tm_hour; cal.minute = tm_local.tm_min; cal.second = tm_local.tm_sec; cal.weekday = tm_local.tm_wday;
    const int64_t local_as_utc = civil_to_epoch_sec(cal.year, cal.month, cal.day, cal.hour, cal.minute, cal.second);
    cal.utc_offset_sec = static_cast<int>(local_as_utc - sec_utc); cal.day_part = classify_day_part(cal.hour); return cal;
}
ManualClock::ManualClock(int64_t wall, int64_t mono, int offset) : wall_ms_(wall), monotonic_ms_(mono), utc_offset_sec_(offset) {}
ClockStamp ManualClock::now() const { std::lock_guard<std::mutex> lock(mutex_); return {wall_ms_, monotonic_ms_}; }
LocalCalendar ManualClock::local_calendar(int64_t wall_ms) const { int offset; { std::lock_guard<std::mutex> lock(mutex_); offset = utc_offset_sec_; } return calendar_from_fixed_offset(wall_ms, offset); }
void ManualClock::set_wall_ms(int64_t value) { std::lock_guard<std::mutex> lock(mutex_); wall_ms_ = value; }
void ManualClock::set_monotonic_ms(int64_t value) { std::lock_guard<std::mutex> lock(mutex_); monotonic_ms_ = value; }
void ManualClock::set_utc_offset_sec(int value) { std::lock_guard<std::mutex> lock(mutex_); utc_offset_sec_ = value; }
void ManualClock::advance_ms(int64_t delta) { std::lock_guard<std::mutex> lock(mutex_); wall_ms_ += delta; monotonic_ms_ += delta; }
} // namespace simulacrum::nexus
