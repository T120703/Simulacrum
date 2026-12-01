#pragma once

#include "rag-store/store_config.hpp"
#include "rag-store/store_status.hpp"
#include "rag-store/store_types.hpp"

#include <memory>
#include <string>
#include <vector>

namespace simulacrum::rag {

class RagStore {
public:
    RagStore();
    ~RagStore();

    RagStore(const RagStore&) = delete;
    RagStore& operator=(const RagStore&) = delete;

    Result<void> open(const StoreConfig& config);
    Result<void> open(const std::string& config_json_path);
    Result<void> open_in_memory(const StoreConfig& config = {});
    Result<void> flush();
    void         close();
    bool         is_open() const;

    Result<UpsertResult>      upsert(const UpsertRequest& request);
    Result<BatchUpsertResult> upsert_batch(const BatchUpsertRequest& request);
    Result<bool>              remove(const std::string& id);
    Result<size_t>            remove_by_filter(const MetadataFilter& filter);
    Result<void>              clear();

    Result<RagRecord>              get(const std::string& id, bool include_embedding = false) const;
    Result<bool>                   exists(const std::string& id) const;
    Result<std::vector<RagRecord>> find_by_metadata(const MetadataFilter& filter,
                                                    size_t limit = 100,
                                                    size_t offset = 0) const;
    Result<SearchResult>           search(const SearchRequest& request,
                                          bool collect_metrics = false) const;

    StoreStats stats() const;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace simulacrum::rag
