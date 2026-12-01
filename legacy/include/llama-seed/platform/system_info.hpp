#pragma once
#include <cstddef>

namespace llamaseed::sys {
    size_t get_process_rss_kb();
    size_t get_available_ram_kb();
    int    get_cpu_core_count();
    bool   has_thermal_zones();
    double read_thermal_zone_temp(int zone = 0);
} // namespace llamaseed::sys