#pragma once

#include "nexus/clock/clock.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace simulacrum::nexus {

using ClockCallback = std::function<void(const ClockEvent&)>;

struct TimerOptions {
    std::string tag;
    std::string session_id;
    bool        coalesce_missed = true;
};

struct IdleWatchConfig {
    std::string tag;
    std::string session_id;        // empty = global activity across all sessions
    int64_t     threshold_ms = 60000;
    bool        repeat       = false;
};

// Single event-driven scheduler supporting manual poll_due() and an optional driver.
// Callbacks are never invoked while internal mutexes are held.
class TimerScheduler {
public:
    explicit TimerScheduler(IClock::Ptr clock = nullptr);
    ~TimerScheduler();

    TimerScheduler(const TimerScheduler&) = delete;
    TimerScheduler& operator=(const TimerScheduler&) = delete;

    IClock::Ptr clock() const noexcept;

    TimerId schedule_after(int64_t delay_ms, ClockCallback cb, TimerOptions opts = {});
    TimerId schedule_every(int64_t interval_ms, ClockCallback cb, TimerOptions opts = {});
    TimerId schedule_at_wall(int64_t target_wall_ms, ClockCallback cb, TimerOptions opts = {});

    TimerId watch_idle(const IdleWatchConfig& cfg, ClockCallback cb);
    void    notify_activity(const std::string& session_id = "");

    TimerId watch_daypart_change(ClockCallback cb, std::string tag = "daypart");

    bool   cancel(TimerId id);
    void   clear_all();
    size_t active_timer_count() const;

    size_t                 poll_due();
    std::optional<int64_t> ms_until_next_due() const;

    bool start();
    void stop();
    bool is_running() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace simulacrum::nexus
