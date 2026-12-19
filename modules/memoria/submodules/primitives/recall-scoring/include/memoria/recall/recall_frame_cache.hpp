#pragma once
#include "memoria/recall/recall_types.hpp"
#include <functional>
#include <list>
#include <mutex>
namespace simulacrum::memoria {
class RecallFrameCache {
public:
    using VersionLookupFn = std::function<std::optional<uint64_t>(const std::string&)>;
    explicit RecallFrameCache(size_t capacity = 32);
    void set_capacity(size_t capacity);
    void clear();
    void put(RecallFrame frame);
    std::optional<RecallFrame> get(const std::string& scope_key);
    std::optional<RecallFrame> get_if_fresh(const std::string& scope_key, const std::string& signature,
        uint64_t current_revision, const VersionLookupFn& version_lookup = {});
    void mark_memory_changed(const std::string& memory_id);
    void mark_topic_changed(const std::string& topic_id);
    void mark_all_stale();
    void release_scope(const std::string& scope_key);
    void release();
    size_t size() const;
private:
    struct Node { RecallFrame frame; std::list<std::string>::iterator lru; };
    void touch_locked(typename std::unordered_map<std::string, Node>::iterator it);
    void trim_locked();
    mutable std::mutex mutex_;
    size_t capacity_;
    std::list<std::string> lru_;
    std::unordered_map<std::string, Node> frames_;
};
}
