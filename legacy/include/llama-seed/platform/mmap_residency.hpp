#pragma once
#include <string>
#include <vector>
#include <cstddef>

namespace llamaseed {

struct ResidencyStats {
    size_t mapped_bytes   = 0;
    size_t resident_bytes = 0;
};

class MmapResidency {
public:
    explicit MmapResidency(std::string model_path);
    size_t park();
    size_t advise_resident();
    size_t prefetch(size_t chunk_bytes, size_t max_bytes = 0);
    ResidencyStats stats() const;
private:
    struct Region { void* addr; size_t len; };
    std::string path_;
    std::vector<Region> regions_;
    void scan_maps();
};

} // namespace llamaseed