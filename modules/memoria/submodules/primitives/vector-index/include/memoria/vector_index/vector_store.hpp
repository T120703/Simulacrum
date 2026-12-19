#pragma once

#include "memoria/vector_index/vector_types.hpp"
#include <memory>
#include <string>
#include <vector>

namespace simulacrum::memoria {
class VectorStore {
public:
    VectorStore();
    ~VectorStore();
    VectorStore(const VectorStore&) = delete;
    VectorStore& operator=(const VectorStore&) = delete;
    Result<void> open(const VectorStoreConfig& config);
    Result<void> open_in_memory(const VectorStoreConfig& config = {});
    Result<void> flush();
    void close();
    bool is_open() const;
    Result<UpsertResult> upsert(const UpsertRequest& request);
    Result<BatchUpsertResult> upsert_batch(const BatchUpsertRequest& request);
    Result<bool> update_metadata(const std::string& id, const MetadataMap& metadata);
    Result<bool> remove(const std::string& id);
    Result<size_t> remove_by_filter(const MetadataFilter& filter);
    Result<void> clear();
    Result<VectorRecord> get(const std::string& id, bool include_embedding = false) const;
    Result<bool> exists(const std::string& id) const;
    Result<std::vector<VectorRecord>> find_by_metadata(const MetadataFilter& filter,
                                                       size_t limit = 100, size_t offset = 0) const;
    Result<VectorSearchResult> search(const VectorSearchRequest& request, bool collect_metrics = false) const;
    VectorStoreStats stats() const;
private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace simulacrum::memoria
