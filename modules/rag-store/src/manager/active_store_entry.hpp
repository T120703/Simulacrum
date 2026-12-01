#pragma once

#include "rag-store/store_config.hpp"
#include "rag-store/store_types.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace simulacrum::rag {

class RagStore;

struct ActiveStoreEntry {
    std::string                      store_id;
    StorageMode                      storage_mode = StorageMode::Disk;
    bool                             lock_memory  = false;
    std::string                      normalized_db_path;
    std::unique_ptr<RagStore>        store;
    std::atomic<int32_t>             active_leases{0};
    std::list<std::string>::iterator lru_it;
};

} // namespace simulacrum::rag
