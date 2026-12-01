#include "llama-seed/platform/mmap_residency.hpp"
#include <fstream>
#include <sstream>
#include <sys/mman.h>
#include <unistd.h>

namespace llamaseed {

MmapResidency::MmapResidency(std::string model_path) : path_(std::move(model_path)) {
    scan_maps();
}

void MmapResidency::scan_maps() {
    regions_.clear();
    std::ifstream f("/proc/self/maps");
    std::string line;
    while (std::getline(f, line)) {
        if (line.find(path_) == std::string::npos) continue;
        // parse "start-end perms offset dev inode pathname"
        size_t dash = line.find('-');
        if (dash == std::string::npos) continue;
        unsigned long start = std::stoul(line.substr(0, dash), nullptr, 16);
        size_t space = line.find(' ', dash);
        unsigned long end = std::stoul(line.substr(dash+1, space-dash-1), nullptr, 16);
        regions_.push_back({reinterpret_cast<void*>(start), end - start});
    }
}

size_t MmapResidency::park() {
    size_t total = 0;
#ifdef __linux__
    for (auto& r : regions_) {
        if (madvise(r.addr, r.len, MADV_DONTNEED) == 0) total += r.len;
    }
#endif
    return total;
}

size_t MmapResidency::advise_resident() {
    size_t total = 0;
#ifdef __linux__
    for (auto& r : regions_) {
        if (madvise(r.addr, r.len, MADV_WILLNEED) == 0) total += r.len;
    }
#endif
    return total;
}

size_t MmapResidency::prefetch(size_t chunk_bytes, size_t max_bytes) {
    size_t total = 0;
#ifdef __linux__
    for (auto& r : regions_) {
        size_t limit = r.len;
        if (max_bytes && total + limit > max_bytes) limit = (max_bytes > total) ? max_bytes - total : 0;
        for (size_t off = 0; off < limit; off += chunk_bytes) {
            volatile char c = *reinterpret_cast<volatile char*>(static_cast<char*>(r.addr) + off);
            (void)c;
            total += chunk_bytes;
            if (max_bytes && total >= max_bytes) break;
        }
        if (max_bytes && total >= max_bytes) break;
    }
#endif
    return total;
}

ResidencyStats MmapResidency::stats() const {
    ResidencyStats s;
    for (auto& r : regions_) s.mapped_bytes += r.len;
    // resident approximated by mapped (simplified)
    s.resident_bytes = s.mapped_bytes;
    return s;
}

} // namespace llamaseed