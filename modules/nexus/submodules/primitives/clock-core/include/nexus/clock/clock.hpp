#pragma once

#include "nexus/clock/clock_types.hpp"

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>

namespace simulacrum::nexus {

// Thread-safe time source abstraction.
class IClock {
public:
    using Ptr = std::shared_ptr<IClock>;
    virtual ~IClock() = default;

    virtual ClockStamp    now() const = 0;
    virtual LocalCalendar local_calendar(int64_t wall_ms) const = 0;

    int64_t       now_wall_ms() const      { return now().wall_ms; }
    int64_t       now_monotonic_ms() const { return now().monotonic_ms; }
    LocalCalendar now_local() const        { return local_calendar(now_wall_ms()); }
};

// Real OS wall-clock + steady_clock implementation.
class SystemClock final : public IClock {
public:
    explicit SystemClock(std::optional<int> fixed_utc_offset_sec = std::nullopt);

    ClockStamp    now() const override;
    LocalCalendar local_calendar(int64_t wall_ms) const override;

private:
    std::optional<int> fixed_utc_offset_sec_;
};

// Deterministic virtual clock for unit tests and replay (no wall-time sleeping required).
class ManualClock final : public IClock {
public:
    explicit ManualClock(int64_t initial_wall_ms = 0,
                         int64_t initial_monotonic_ms = 0,
                         int utc_offset_sec = 0);

    ClockStamp    now() const override;
    LocalCalendar local_calendar(int64_t wall_ms) const override;

    void set_wall_ms(int64_t wall_ms);
    void set_monotonic_ms(int64_t monotonic_ms);
    void set_utc_offset_sec(int offset_sec);
    void advance_ms(int64_t delta_ms);

private:
    mutable std::mutex mutex_;
    int64_t            wall_ms_        = 0;
    int64_t            monotonic_ms_   = 0;
    int                utc_offset_sec_ = 0;
};

} // namespace simulacrum::nexus
