#pragma once

#include "manager/active_store_entry.hpp"

namespace simulacrum::rag {

class StoreLease::Impl {
public:
    explicit Impl(std::shared_ptr<ActiveStoreEntry> e) : entry(std::move(e)) {
        if (entry) entry->active_leases.fetch_add(1, std::memory_order_acq_rel);
    }
    ~Impl() {
        if (entry) entry->active_leases.fetch_sub(1, std::memory_order_acq_rel);
    }
    std::shared_ptr<ActiveStoreEntry> entry;
};

} // namespace simulacrum::rag
