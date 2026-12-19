#pragma once

#include <cstdint>
#include <string>

namespace simulacrum::nexus {

using TimerId = uint64_t;

enum class DayPart : uint8_t {
    Night = 0,  // 00:00 - 04:59
    Dawn,       // 05:00 - 06:59
    Morning,    // 07:00 - 11:59
    Afternoon,  // 12:00 - 17:59
    Evening     // 18:00 - 23:59
};

const char* day_part_name(DayPart part) noexcept;
DayPart     classify_day_part(int hour) noexcept;

struct LocalCalendar {
    int     year           = 1970;
    int     month          = 1;  // 1..12
    int     day            = 1;  // 1..31
    int     hour           = 0;  // 0..23
    int     minute         = 0;  // 0..59
    int     second         = 0;  // 0..59
    int     weekday        = 0;  // 0=Sun..6=Sat
    int     utc_offset_sec = 0;
    DayPart day_part       = DayPart::Night;
};

struct ClockStamp {
    int64_t wall_ms      = 0; // Unix epoch ms (UTC)
    int64_t monotonic_ms = 0; // Steady clock ms (immune to NTP/OS wall jumps)
};

enum class ClockEventKind : uint8_t {
    Tick = 0,
    TimerFired,
    IdleReached,
    ActivityResumed,
    DayPartChanged
};

const char* clock_event_kind_name(ClockEventKind kind) noexcept;

struct ClockEvent {
    ClockEventKind kind             = ClockEventKind::Tick;
    ClockStamp     stamp{};
    uint64_t       seq              = 0;
    int64_t        delta_ms         = 0;
    TimerId        timer_id         = 0;
    std::string    tag;
    std::string    session_id;
    DayPart        prev_day_part    = DayPart::Night;
    DayPart        current_day_part = DayPart::Night;
    int64_t        idle_duration_ms = 0;
};

} // namespace simulacrum::nexus
