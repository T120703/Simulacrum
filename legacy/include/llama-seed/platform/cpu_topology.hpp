// include/llama-seed/cpu_topology.hpp
#pragma once

#include <string>
#include <vector>
#include <cstddef>
#include <cstdint>

namespace llamaseed {

// =============================================================================
// CORE CLASSIFICATION
// =============================================================================
enum class CoreClass {
    Little,     // Cortex-A55/A53 class (capacity < 600)
    Mid,        // Cortex-A76/A77 class (600 ≤ capacity < 1024)
    Big,        // Cortex-A78/X1/X2/X3 class (capacity ≥ 1024)
    Unknown
};

inline const char* core_class_name(CoreClass c) {
    switch (c) {
        case CoreClass::Little:   return "little";
        case CoreClass::Mid:      return "mid";
        case CoreClass::Big:      return "big";
        case CoreClass::Unknown:  return "unknown";
    }
    return "?";
}

// =============================================================================
// CPU TOPOLOGY DESCRIPTOR
// =============================================================================
struct CoreInfo {
    int         id;
    int         capacity;       // dari /sys/devices/system/cpu/cpuN/cpu_capacity
    CoreClass   cls;
    int         cur_freq_khz;   // dari /sys/devices/system/cpu/cpuN/cpufreq/scaling_cur_freq
    bool        online;
};

// =============================================================================
// CPU TOPOLOGY (Singleton-style, detect sekali)
// =============================================================================
class CpuTopology {
public:
    // Deteksi otomatis saat construction
    CpuTopology();
    
    // =========================================================================
    // DETECTION API
    // =========================================================================
    // Scan semua CPU cores dan klasifikasikan
    void detect();
    
    // =========================================================================
    // QUERY API
    // =========================================================================
    const std::vector<CoreInfo>& all_cores() const { return cores_; }
    
    std::vector<int> cores_of(CoreClass cls) const;
    std::vector<int> little_cores() const { return cores_of(CoreClass::Little); }
    std::vector<int> mid_cores()    const { return cores_of(CoreClass::Mid); }
    std::vector<int> big_cores()    const { return cores_of(CoreClass::Big); }
    
    int total_cores()   const { return static_cast<int>(cores_.size()); }
    int little_count()  const { return static_cast<int>(little_cores().size()); }
    int mid_count()     const { return static_cast<int>(mid_cores().size()); }
    int big_count()     const { return static_cast<int>(big_cores().size()); }
    
    bool has_big_cores()    const { return big_count() > 0; }
    bool has_mid_cores()    const { return mid_count() > 0; }
    bool detection_ok()     const { return detection_ok_; }
    
    // =========================================================================
    // AUTO-CONFIGURATION API (untuk PerformanceMode)
    // =========================================================================
    // Return core IDs yang cocok untuk mode performa tertentu
    //   - prefill: cores untuk fase prefill (compute-bound)
    //   - generation: cores untuk fase generation (memory-bound)
    struct AffinityConfig {
        std::vector<int> prefill_cores;
        std::vector<int> generation_cores;
        int              prefill_threads;
        int              generation_threads;
        std::string      description;
    };
    
    // Untuk mode Hybrid (big→prefill, little→gen)
    AffinityConfig hybrid_config() const;
    // Untuk mode Performance (semua big, atau fallback)
    AffinityConfig performance_config() const;
    // Untuk mode BatterySaver (semua little)
    AffinityConfig battery_saver_config() const;
    // Untuk mode Balanced (semua cores)
    AffinityConfig balanced_config() const;
    
    // =========================================================================
    // DIAGNOSTICS
    // =========================================================================
    std::string to_string() const;
    std::string to_json() const;
    std::string topology_signature() const;  // e.g., "6L+2B" atau "4L+3M+1B"
    
private:
    std::vector<CoreInfo> cores_;
    bool detection_ok_ = false;
    
    // Helpers
    static int read_cpu_capacity(int cpu_id);
    static int read_cpu_freq_khz(int cpu_id);
    static bool is_cpu_online(int cpu_id);
    static CoreClass classify_capacity(int capacity);
};

} // namespace llamaseed