#include "llama-seed/platform/system_info.hpp"
#include <fstream>
#include <sstream>
#include <string>

namespace llamaseed::sys {

size_t get_process_rss_kb() {
    std::ifstream f("/proc/self/status");
    if (!f.is_open()) return 0;
    std::string line;
    while (std::getline(f, line)) {
        if (line.rfind("VmRSS:", 0) == 0) {
            std::istringstream iss(line.substr(6));
            size_t rss; iss >> rss;
            return rss;
        }
    }
    return 0;
}

size_t get_available_ram_kb() {
    std::ifstream f("/proc/meminfo");
    if (!f.is_open()) return 0;
    std::string line;
    while (std::getline(f, line)) {
        if (line.rfind("MemAvailable:", 0) == 0) {
            std::istringstream iss(line.substr(13));
            size_t avail; iss >> avail;
            return avail;
        }
    }
    return 0;
}

int get_cpu_core_count() {
    std::ifstream f("/proc/cpuinfo");
    if (!f.is_open()) return 0;
    std::string line;
    int cores = 0;
    while (std::getline(f, line)) {
        if (line.rfind("processor", 0) == 0) cores++;
    }
    return cores;
}

bool has_thermal_zones() {
    std::ifstream f("/sys/class/thermal/thermal_zone0/temp");
    return f.is_open();
}

double read_thermal_zone_temp(int zone) {
    std::string path = "/sys/class/thermal/thermal_zone" +
                       std::to_string(zone) + "/temp";
    std::ifstream f(path);
    if (!f.is_open()) return 0.0;
    int milli_c; f >> milli_c;
    return milli_c / 1000.0;
}

} // namespace llamaseed::sys