// src/llama-seed/cpu_topology.cpp
#include "llama-seed/platform/cpu_topology.hpp"

#include <fstream>
#include <sstream>
#include <iostream>
#include <algorithm>
#include <dirent.h>
#include <sys/sysinfo.h>

namespace llamaseed {

// =============================================================================
// THRESHOLD KLASIFIKASI
// =============================================================================
// Berdasarkan data empiris dari berbagai chipset ARM:
//   - Cortex-A55/A53: capacity 300-500
//   - Cortex-A76/A77: capacity 600-800
//   - Cortex-A78/X1:  capacity 1024
//   - Cortex-X2/X3:   capacity 1280-1500
// =============================================================================
namespace threshold {
    constexpr int MID_MIN  = 600;   // < 600 = little
    constexpr int BIG_MIN  = 1024;  // ≥ 1024 = big
}

// =============================================================================
// HELPERS: BACA SYSFS
// =============================================================================
int CpuTopology::read_cpu_capacity(int cpu_id) {
    std::string path = "/sys/devices/system/cpu/cpu" + 
                       std::to_string(cpu_id) + "/cpu_capacity";
    std::ifstream f(path);
    if (!f.is_open()) return -1;
    int cap = 0;
    f >> cap;
    return cap;
}

int CpuTopology::read_cpu_freq_khz(int cpu_id) {
    std::string path = "/sys/devices/system/cpu/cpu" + 
                       std::to_string(cpu_id) + 
                       "/cpufreq/scaling_cur_freq";
    std::ifstream f(path);
    if (!f.is_open()) return 0;
    int freq = 0;
    f >> freq;
    return freq;
}

bool CpuTopology::is_cpu_online(int cpu_id) {
    // CPU 0 selalu online (boot CPU)
    if (cpu_id == 0) return true;
    
    std::string path = "/sys/devices/system/cpu/cpu" + 
                       std::to_string(cpu_id) + "/online";
    std::ifstream f(path);
    if (!f.is_open()) {
        // Jika file tidak ada, asumsikan online (common di beberapa device)
        return true;
    }
    int val = 0;
    f >> val;
    return val == 1;
}

CoreClass CpuTopology::classify_capacity(int capacity) {
    if (capacity < 0) return CoreClass::Unknown;
    if (capacity < threshold::MID_MIN) return CoreClass::Little;
    if (capacity < threshold::BIG_MIN) return CoreClass::Mid;
    return CoreClass::Big;
}

// =============================================================================
// DETECTION
// =============================================================================
CpuTopology::CpuTopology() {
    detect();
}

// src/llama-seed/cpu_topology.cpp — ganti bagian detect() log
void CpuTopology::detect() {
    cores_.clear();
    detection_ok_ = false;
    
    int num_cpus = get_nprocs();
    if (num_cpus <= 0) return;
    
    for (int i = 0; i < num_cpus; i++) {
        CoreInfo info;
        info.id           = i;
        info.capacity     = read_cpu_capacity(i);
        info.cur_freq_khz = read_cpu_freq_khz(i);
        info.online       = is_cpu_online(i);
        info.cls          = classify_capacity(info.capacity);
        cores_.push_back(info);
    }
    
    if (cores_.empty()) return;
    
    // Fallback heuristic jika sysfs tidak accessible
    bool all_unknown = true;
    for (const auto& c : cores_) {
        if (c.cls != CoreClass::Unknown) { all_unknown = false; break; }
    }
    
    if (all_unknown && cores_.size() > 1) {
        size_t n = cores_.size();
        size_t big_count = std::min<size_t>((n + 3) / 4, 2);
        size_t little_count = n - big_count;
        
        for (size_t i = 0; i < n; i++) {
            if (i < little_count) {
                cores_[i].cls = CoreClass::Little;
                cores_[i].capacity = 500;
            } else {
                cores_[i].cls = CoreClass::Big;
                cores_[i].capacity = 1024;
            }
        }
    }
    
    detection_ok_ = true;
    // SILENT: tidak log di sini, banner di-print di runner
}

// =============================================================================
// QUERY
// =============================================================================
std::vector<int> CpuTopology::cores_of(CoreClass cls) const {
    std::vector<int> result;
    for (const auto& c : cores_) {
        if (c.cls == cls && c.online) {
            result.push_back(c.id);
        }
    }
    return result;
}

// =============================================================================
// AUTO-CONFIGURATION
// =============================================================================
// =============================================================================
// AUTO-CONFIGURATION
// =============================================================================

CpuTopology::AffinityConfig CpuTopology::hybrid_config() const {
    AffinityConfig cfg;  // OK: sudah di dalam scope function milik CpuTopology
    
    // PREFILL: cores tercepat (compute-bound, butuh IPC tinggi)
    if (has_big_cores()) {
        cfg.prefill_cores   = big_cores();
        cfg.prefill_threads = std::min(big_count(), 4);
    } else if (has_mid_cores()) {
        cfg.prefill_cores   = mid_cores();
        cfg.prefill_threads = std::min(mid_count(), 4);
    } else {
        // Tidak ada big/mid core → gunakan semua core
        cfg.prefill_cores.clear();  // empty = all cores
        cfg.prefill_threads = std::min(total_cores(), 4);
    }
    
    // GENERATION: cores efisien (memory-bound, hemat energi)
    if (little_count() > 0) {
        cfg.generation_cores   = little_cores();
        cfg.generation_threads = std::min(little_count(), 4);
    } else {
        // Device uniform (mis. 8x big) → pakai semua core
        cfg.generation_cores.clear();
        cfg.generation_threads = std::min(total_cores(), 4);
    }
    
    cfg.description = "Hybrid: " +
                      std::to_string(cfg.prefill_cores.empty()
                          ? total_cores() : cfg.prefill_cores.size()) +
                      " cores (prefill) -> " +
                      std::to_string(cfg.generation_cores.empty()
                          ? total_cores() : cfg.generation_cores.size()) +
                      " cores (gen)";
    return cfg;
}

CpuTopology::AffinityConfig CpuTopology::performance_config() const {
    AffinityConfig cfg;
    
    if (has_big_cores()) {
        cfg.prefill_cores     = big_cores();
        cfg.generation_cores  = big_cores();
        cfg.prefill_threads   = std::min(big_count(), 4);
        cfg.generation_threads = std::min(big_count(), 4);
    } else if (has_mid_cores()) {
        cfg.prefill_cores     = mid_cores();
        cfg.generation_cores  = mid_cores();
        cfg.prefill_threads   = std::min(mid_count(), 4);
        cfg.generation_threads = std::min(mid_count(), 4);
    } else {
        cfg.prefill_cores.clear();
        cfg.generation_cores.clear();
        cfg.prefill_threads   = std::min(total_cores(), 4);
        cfg.generation_threads = std::min(total_cores(), 4);
    }
    
    cfg.description = "Performance: " +
                      std::to_string(cfg.prefill_cores.empty()
                          ? total_cores() : cfg.prefill_cores.size()) +
                      " fast cores";
    return cfg;
}

CpuTopology::AffinityConfig CpuTopology::battery_saver_config() const {
    AffinityConfig cfg;
    
    if (little_count() > 0) {
        cfg.prefill_cores     = little_cores();
        cfg.generation_cores  = little_cores();
        cfg.prefill_threads   = std::min(little_count(), 4);
        cfg.generation_threads = std::min(little_count(), 4);
    } else {
        // Tidak ada little cores → semua core dengan thread count rendah
        cfg.prefill_cores.clear();
        cfg.generation_cores.clear();
        cfg.prefill_threads   = std::min(total_cores(), 2);
        cfg.generation_threads = std::min(total_cores(), 2);
    }
    
    cfg.description = "Battery: " +
                      std::to_string(cfg.prefill_cores.empty()
                          ? total_cores() : cfg.prefill_cores.size()) +
                      " efficient cores";
    return cfg;
}

CpuTopology::AffinityConfig CpuTopology::balanced_config() const {
    AffinityConfig cfg;
    
    // Semua phase, semua core
    cfg.prefill_cores.clear();      // empty = all cores
    cfg.generation_cores.clear();
    cfg.prefill_threads   = std::min(total_cores(), 4);
    cfg.generation_threads = std::min(total_cores(), 4);
    
    cfg.description = "Balanced: all " + std::to_string(total_cores()) + " cores";
    return cfg;
}

// =============================================================================
// DIAGNOSTICS
// =============================================================================
std::string CpuTopology::topology_signature() const {
    std::ostringstream oss;
    int lc = little_count();
    int mc = mid_count();
    int bc = big_count();
    
    if (lc > 0) oss << lc << "L";
    if (mc > 0) {
        if (lc > 0) oss << "+";
        oss << mc << "M";
    }
    if (bc > 0) {
        if (lc > 0 || mc > 0) oss << "+";
        oss << bc << "B";
    }
    
    if (oss.str().empty()) {
        oss << total_cores() << "cores";
    }
    
    return oss.str();
}

std::string CpuTopology::to_string() const {
    std::ostringstream oss;
    oss << "CPU Topology: " << topology_signature() << " (" 
        << total_cores() << " cores total)\n";
    
    for (const auto& c : cores_) {
        oss << "  CPU " << c.id << ": "
            << core_class_name(c.cls)
            << " (capacity=" << c.capacity
            << ", freq=" << (c.cur_freq_khz / 1000) << "MHz"
            << ", " << (c.online ? "online" : "offline") << ")\n";
    }
    
    return oss.str();
}

std::string CpuTopology::to_json() const {
    std::ostringstream oss;
    oss << "{\n";
    oss << "  \"topology_signature\": \"" << topology_signature() << "\",\n";
    oss << "  \"total_cores\": " << total_cores() << ",\n";
    oss << "  \"little_count\": " << little_count() << ",\n";
    oss << "  \"mid_count\": " << mid_count() << ",\n";
    oss << "  \"big_count\": " << big_count() << ",\n";
    oss << "  \"detection_ok\": " << (detection_ok_ ? "true" : "false") << ",\n";
    oss << "  \"cores\": [\n";
    
    for (size_t i = 0; i < cores_.size(); i++) {
        const auto& c = cores_[i];
        oss << "    {\"id\": " << c.id
            << ", \"class\": \"" << core_class_name(c.cls) << "\""
            << ", \"capacity\": " << c.capacity
            << ", \"freq_khz\": " << c.cur_freq_khz
            << ", \"online\": " << (c.online ? "true" : "false") << "}";
        if (i < cores_.size() - 1) oss << ",";
        oss << "\n";
    }
    
    oss << "  ]\n";
    oss << "}";
    return oss.str();
}

} // namespace llamaseed