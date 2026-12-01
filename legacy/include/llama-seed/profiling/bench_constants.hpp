#pragma once

namespace llamaseed::bench {
    constexpr int DEFAULT_MAX_TOKENS           = 64;
    constexpr int QUICK_MODE_RUNS              = 2;
    constexpr int FULL_MODE_RUNS               = 5;
    constexpr double SAFE_RSS_MARGIN_RATIO     = 0.80;
    constexpr int MEMORY_LEAK_THRESHOLD_KB     = 50000;
    constexpr int THERMAL_DEGRADATION_THRESHOLD_PCT = 20;
    constexpr int TTFT_POOR_UX_THRESHOLD_MS    = 5000;
    constexpr int LEAK_TEST_TURNS_QUICK        = 5;
    constexpr int LEAK_TEST_TURNS_FULL         = 10;
    constexpr int THERMAL_RUNS_QUICK           = 5;
    constexpr int THERMAL_RUNS_FULL            = 10;
} // namespace llamaseed::bench