#include "memoria/engine/memoria_store.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <future>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace simulacrum::memoria;

namespace {
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error("MEMORIA_ENGINE_E2E_FAIL: " + message);
}

struct TempDir {
    std::filesystem::path path;
    TempDir() {
        const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() / ("memoria-e2e-" + std::to_string(tick));
        std::filesystem::create_directories(path);
    }
    ~TempDir() { std::error_code ec; std::filesystem::remove_all(path, ec); }
};

class BlockingEmbeddingAdapter final : public EmbeddingAdapter {
public:
    bool initialize(const std::string&) override { return true; }
    bool ready() const override { return true; }
    int32_t dimension() const override { return 4; }
    EmbeddingIdentityInfo identity() const override {
        EmbeddingIdentityInfo info;
        info.model_id = "memoria-e2e-blocking";
        info.dimension = 4;
        return info;
    }
    std::vector<float> embed(const std::string&) override {
        std::unique_lock<std::mutex> lock(mutex_);
        if (block_) {
            entered_ = true;
            condition_.notify_all();
            condition_.wait(lock, [this] { return released_; });
        }
        return {1.0f, 0.0f, 0.0f, 0.0f};
    }
    void set_blocking() {
        std::lock_guard<std::mutex> lock(mutex_);
        block_ = true;
        entered_ = false;
        released_ = false;
    }
    bool wait_until_entered(std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(mutex_);
        return condition_.wait_for(lock, timeout, [this] { return entered_; });
    }
    void release() {
        std::lock_guard<std::mutex> lock(mutex_);
        released_ = true;
        condition_.notify_all();
    }
private:
    std::mutex mutex_;
    std::condition_variable condition_;
    bool block_ = false;
    bool entered_ = false;
    bool released_ = false;
};

class BlockingRerankerAdapter final : public RerankerAdapter {
public:
    bool ready() const override { return true; }
    std::string model_id() const override { return "memoria-e2e-blocking-reranker"; }
    std::vector<float> score_pairs(const std::string&, const std::vector<std::string>& passages) override {
        std::unique_lock<std::mutex> lock(mutex_);
        entered_ = true;
        condition_.notify_all();
        condition_.wait(lock, [this] { return released_; });
        return std::vector<float>(passages.size(), 0.8f);
    }
    bool wait_until_entered(std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(mutex_);
        return condition_.wait_for(lock, timeout, [this] { return entered_; });
    }
    void release() {
        std::lock_guard<std::mutex> lock(mutex_);
        released_ = true;
        condition_.notify_all();
    }
private:
    std::mutex mutex_;
    std::condition_variable condition_;
    bool entered_ = false;
    bool released_ = false;
};

class MockMemoriaEmbedder final : public EmbeddingAdapter {
public:
    bool initialize(const std::string&) override { return true; }
    bool ready() const override { return true; }
    int32_t dimension() const override { return 4; }
    EmbeddingIdentityInfo identity() const override {
        EmbeddingIdentityInfo info;
        info.model_id = "memoria-e2e-mock";
        info.model_version = "1";
        info.dimension = 4;
        info.normalize = true;
        return info;
    }
    std::vector<float> embed(const std::string&) override { return {0.5f, 0.5f, 0.5f, 0.5f}; }
};

class MockReranker final : public RerankerAdapter {
public:
    bool ready() const override { return true; }
    std::string model_id() const override { return "memoria-e2e-mock-reranker"; }
    std::vector<float> score_pairs(const std::string&, const std::vector<std::string>& passages) override {
        ++calls;
        return std::vector<float>(passages.size(), 0.9f);
    }
    std::atomic<int> calls{0};
};

void test_add_embedding_does_not_hold_store_lock() {
    TempDir tmp;
    MemoriaConfig config;
    config.storage_dir = tmp.path.string();
    config.fingerprint_policy = FingerprintMismatchPolicy::LexicalFallback;
    auto embedder = std::make_shared<BlockingEmbeddingAdapter>();
    MemoriaStore store;
    require(store.open(config, embedder).ok(), "open store with blocking embedder");
    auto baseline = store.add("atomic.fact", Json{{"llm_content", {{"text", "baseline"}}}});
    require(baseline.ok(), "add baseline record: " + baseline.error_message);

    embedder->set_blocking();
    std::thread adding([&] {
        (void)store.add("atomic.fact", Json{{"llm_content", {{"text", "blocked embedding"}}}});
    });
    const bool entered = embedder->wait_until_entered(std::chrono::seconds(5));
    bool get_finished_before_release = false;
    std::future<Result<MemoryRecord>> getting;
    if (entered) {
        getting = std::async(std::launch::async, [&] { return store.get(baseline.value.system.memory_id); });
        get_finished_before_release = getting.wait_for(std::chrono::milliseconds(250)) == std::future_status::ready;
    }

    embedder->release();
    adding.join();
    if (getting.valid()) getting.wait();
    require(entered, "add reached blocking embedder");
    require(get_finished_before_release, "get completes while add is blocked in embed");
}

void test_overwrite_embedding_does_not_hold_store_lock() {
    TempDir tmp;
    MemoriaConfig config;
    config.storage_dir = tmp.path.string();
    config.fingerprint_policy = FingerprintMismatchPolicy::LexicalFallback;
    auto embedder = std::make_shared<BlockingEmbeddingAdapter>();
    MemoriaStore store;
    require(store.open(config, embedder).ok(), "open store for overwrite lock test");
    auto baseline = store.add("atomic.fact", Json{{"llm_content", {{"text", "baseline"}}}});
    require(baseline.ok(), "add overwrite baseline");

    embedder->set_blocking();
    std::thread overwriting([&] {
        (void)store.overwrite(baseline.value.system.memory_id,
                              Json{{"llm_content", {{"text", "updated while embedding"}}}});
    });
    const bool entered = embedder->wait_until_entered(std::chrono::seconds(5));
    bool get_finished_before_release = false;
    std::future<Result<MemoryRecord>> getting;
    if (entered) {
        getting = std::async(std::launch::async, [&] { return store.get(baseline.value.system.memory_id); });
        get_finished_before_release = getting.wait_for(std::chrono::milliseconds(250)) == std::future_status::ready;
    }

    embedder->release();
    overwriting.join();
    if (getting.valid()) getting.wait();
    require(entered, "overwrite reached blocking embedder");
    require(get_finished_before_release, "get completes while overwrite is blocked in embed");
}

void test_supersede_embedding_does_not_hold_store_lock() {
    TempDir tmp;
    MemoriaConfig config;
    config.storage_dir = tmp.path.string();
    config.fingerprint_policy = FingerprintMismatchPolicy::LexicalFallback;
    auto embedder = std::make_shared<BlockingEmbeddingAdapter>();
    MemoriaStore store;
    require(store.open(config, embedder).ok(), "open store for supersede lock test");
    auto baseline = store.add("atomic.fact", Json{{"llm_content", {{"text", "baseline"}}}});
    require(baseline.ok(), "add supersede baseline");

    embedder->set_blocking();
    std::thread superseding([&] {
        (void)store.supersede(baseline.value.system.memory_id,
                              Json{{"llm_content", {{"text", "replacement while embedding"}}}});
    });
    const bool entered = embedder->wait_until_entered(std::chrono::seconds(5));
    bool get_finished_before_release = false;
    std::future<Result<MemoryRecord>> getting;
    if (entered) {
        getting = std::async(std::launch::async, [&] { return store.get(baseline.value.system.memory_id); });
        get_finished_before_release = getting.wait_for(std::chrono::milliseconds(250)) == std::future_status::ready;
    }

    embedder->release();
    superseding.join();
    if (getting.valid()) getting.wait();
    require(entered, "supersede reached blocking embedder");
    require(get_finished_before_release, "get completes while supersede is blocked in embed");
}

void test_search_reranker_does_not_hold_store_lock() {
    TempDir tmp;
    MemoriaConfig config;
    config.storage_dir = tmp.path.string();
    config.fingerprint_policy = FingerprintMismatchPolicy::LexicalFallback;
    MemoriaStore store;
    require(store.open(config).ok(), "open store for reranker lock test");
    auto baseline = store.add("atomic.fact", Json{{"llm_content", {{"text", "baseline reranker query"}}}});
    require(baseline.ok(), "add reranker baseline");
    auto reranker = std::make_shared<BlockingRerankerAdapter>();
    store.set_reranker(reranker);

    auto searching = std::async(std::launch::async, [&] { return store.search("baseline reranker query"); });
    const bool entered = reranker->wait_until_entered(std::chrono::seconds(5));
    bool mutation_finished_before_release = false;
    std::future<Result<MemoryRecord>> adding;
    if (entered) {
        adding = std::async(std::launch::async, [&] {
            return store.add("atomic.fact", Json{{"llm_content", {{"text", "concurrent mutation"}}}});
        });
        mutation_finished_before_release = adding.wait_for(std::chrono::milliseconds(250)) == std::future_status::ready;
    }

    reranker->release();
    auto search_result = searching.get();
    if (adding.valid()) adding.wait();
    require(entered, "search reached blocking reranker");
    require(search_result.ok(), "search completes with reranker");
    require(mutation_finished_before_release, "mutation completes while reranker is blocked");
}

void test_recall_embedding_does_not_hold_store_lock() {
    TempDir tmp;
    MemoriaConfig config;
    config.storage_dir = tmp.path.string();
    config.fingerprint_policy = FingerprintMismatchPolicy::LexicalFallback;
    auto embedder = std::make_shared<BlockingEmbeddingAdapter>();
    MemoriaStore store;
    require(store.open(config, embedder).ok(), "open store for recall lock test");
    auto baseline = store.add("atomic.fact", Json{{"llm_content", {{"text", "recall baseline"}}}});
    require(baseline.ok(), "add recall baseline");
    auto recall_config = store.recall_config();
    embedder->set_blocking();

    RecallRequest request;
    request.query_text = "recall baseline";
    auto recalling = std::async(std::launch::async, [&] { return store.recall(request); });
    const bool entered = embedder->wait_until_entered(std::chrono::seconds(5));
    bool config_update_finished_before_release = false;
    std::future<void> updating;
    if (entered) {
        updating = std::async(std::launch::async, [&] { store.set_recall_config(recall_config); });
        config_update_finished_before_release = updating.wait_for(std::chrono::milliseconds(250)) == std::future_status::ready;
    }

    embedder->release();
    auto recall_result = recalling.get();
    if (updating.valid()) updating.wait();
    require(entered, "recall reached blocking embedder");
    require(recall_result.ok(), "recall completes after embedding");
    require(config_update_finished_before_release, "config update completes while recall is blocked in embed");
}

void test_recall_reranker_does_not_hold_store_lock() {
    TempDir tmp;
    MemoriaConfig config;
    config.storage_dir = tmp.path.string();
    config.fingerprint_policy = FingerprintMismatchPolicy::LexicalFallback;
    config.recall.ambiguous_low = 0.0f;
    config.recall.ambiguous_high = 1.0f;
    auto embedder = std::make_shared<MockMemoriaEmbedder>();
    MemoriaStore store;
    require(store.open(config, embedder).ok(), "open store for recall reranker lock test");
    auto baseline = store.add("atomic.fact", Json{{"llm_content", {{"text", "recall reranker baseline"}}}});
    auto tied = store.add("atomic.fact", Json{{"llm_content", {{"text", "recall reranker baseline copy"}}}});
    require(baseline.ok() && tied.ok(), "add tied recall reranker candidates");
    auto recall_config = store.recall_config();
    auto reranker = std::make_shared<BlockingRerankerAdapter>();
    store.set_reranker(reranker);

    RecallRequest request;
    request.query_text = "recall reranker baseline";
    auto recalling = std::async(std::launch::async, [&] { return store.recall(request); });
    const bool entered = reranker->wait_until_entered(std::chrono::seconds(5));
    bool config_update_finished_before_release = false;
    std::future<void> updating;
    if (entered) {
        updating = std::async(std::launch::async, [&] { store.set_recall_config(recall_config); });
        config_update_finished_before_release = updating.wait_for(std::chrono::milliseconds(250)) == std::future_status::ready;
    }

    reranker->release();
    auto recall_result = recalling.get();
    if (updating.valid()) updating.wait();
    require(entered, "recall reached blocking reranker");
    require(recall_result.ok(), "recall completes after reranking");
    require(config_update_finished_before_release, "config update completes while recall is blocked in reranker");
}

void test_store_opens_flushes_and_reopens() {
    TempDir tmp;
    MemoriaConfig config;
    config.storage_dir = tmp.path.string();
    config.fingerprint_policy = FingerprintMismatchPolicy::LexicalFallback;
    MemoriaStore store;
    auto opened = store.open(config);
    require(opened.ok(), "open store without embedder: " + opened.error_message);
    require(store.is_open(), "store reports open");
    require(store.is_lexical_only(), "store without embedder reports lexical-only mode");
    require(store.flush().ok(), "flush open store");
    store.close();
    require(!store.is_open(), "store reports closed");
    require(store.open(config).ok(), "reopen same persistent directory");
    require(store.is_open(), "reopened store reports open");
}

void test_capacity_rejected_record_is_queued_and_indexed_after_restart() {
    TempDir tmp;
    MemoriaConfig config;
    config.storage_dir = tmp.path.string();
    config.fingerprint_policy = FingerprintMismatchPolicy::LexicalFallback;
    config.embedding_prompt = EmbeddingPromptProfile::none(0);
    config.search_per_sector_max_entries = 1;
    auto embedder = std::make_shared<MockMemoriaEmbedder>();
    MemoriaStore store;
    require(store.open(config, embedder).ok(), "open capacity-limited store");
    const std::vector<float> first_embedding = {1, 0, 0, 0};
    const std::vector<float> queued_embedding = {0, 1, 0, 0};
    const std::vector<float> next_queued_embedding = {0, 0, 1, 0};
    auto first = store.add("atomic.fact", Json{{"llm_content", {{"text", "first indexed fact"}}}}, first_embedding);
    auto queued = store.add("atomic.fact", Json{{"llm_content", {{"text", "queued fact"}}}}, queued_embedding);
    auto next_queued = store.add("atomic.fact", Json{{"llm_content", {{"text", "next queued fact"}}}}, next_queued_embedding);
    auto anchor = store.add("atomic.decision", Json{{"metadata", {{"topic_id", "queue-test"}}},
        {"llm_content", {{"text", "HCSR anchor"}}}}, first_embedding);
    require(first.ok(), "add first record: " + first.error_message);
    require(queued.ok(), "add queued record: " + queued.error_message);
    require(next_queued.ok(), "add second queued record: " + next_queued.error_message);
    require(anchor.ok(), "add HCSR anchor record: " + anchor.error_message);
    require(store.link(anchor.value.system.memory_id, queued.value.system.memory_id, RelationType::RelatedTo).ok(),
            "link anchor to queued candidate");
    require(store.link(anchor.value.system.memory_id, next_queued.value.system.memory_id, RelationType::RelatedTo).ok(),
            "link anchor to second queued candidate");
    require(store.rebuild_search_index().ok(), "rebuild continues while overflow records are queued");
    store.close();

    require(store.open(config, embedder).ok(), "reopen and restore pending index queue");
    auto removed = store.remove(first.value.system.memory_id);
    require(removed.ok(), "remove indexed record to free one vector slot");
    SearchQuery query; query.top_k = 5;
    query.anchor_scope.anchor_ids = {anchor.value.system.memory_id};
    query.anchor_scope.relations = {RelationType::RelatedTo};
    query.anchor_scope.max_hops = 1;
    auto result = store.search(queued_embedding, query);
    require(result.ok(), "HCSR-scoped search after draining pending queue");
    require(std::any_of(result.value.hits.begin(), result.value.hits.end(), [&](const auto& hit) {
        return hit.record.system.memory_id == queued.value.system.memory_id;
    }), "oldest capacity-rejected record is indexed after a slot is freed");
    require(std::none_of(result.value.hits.begin(), result.value.hits.end(), [&](const auto& hit) {
        return hit.record.system.memory_id == next_queued.value.system.memory_id;
    }), "later queued record does not overtake the oldest item");
    require(store.remove(queued.value.system.memory_id).ok(), "remove first promoted queued record");
    result = store.search(next_queued_embedding, query);
    require(result.ok() && std::any_of(result.value.hits.begin(), result.value.hits.end(), [&](const auto& hit) {
        return hit.record.system.memory_id == next_queued.value.system.memory_id;
    }), "next FIFO record is indexed when another slot is freed");
}

void test_crud_add_overwrite_archive_and_remove() {
    TempDir tmp;
    MemoriaConfig config;
    config.storage_dir = tmp.path.string();
    config.fingerprint_policy = FingerprintMismatchPolicy::LexicalFallback;
    MemoriaStore store;
    require(store.open(config).ok(), "open store for CRUD");

    const Json original{{"llm_content", {{"text", "original payload"}}}};
    auto added = store.add("atomic.fact", original);
    require(added.ok(), "add record: " + added.error_message);
    const auto memory_id = added.value.system.memory_id;
    require(!memory_id.empty(), "added record has a memory id");
    require(added.value.system.lifecycle_status == "active", "new record is active");
    require(added.value.llm_content.at("text") == "original payload", "added payload is retained");

    const Json replacement{{"llm_content", {{"text", "replacement payload"}}}};
    auto overwritten = store.overwrite(memory_id, replacement);
    require(overwritten.ok(), "overwrite record: " + overwritten.error_message);
    require(overwritten.value.system.memory_id == memory_id, "overwrite keeps memory id");
    require(overwritten.value.llm_content.at("text") == "replacement payload", "overwrite replaces payload");

    auto archived = store.archive(memory_id);
    require(archived.ok(), "archive record: " + archived.error_message);
    require(archived.value.memory_id == memory_id, "archive identifies record");
    require(archived.value.previous_status == "active" && archived.value.new_status == "archived",
            "archive reports active-to-archived transition");
    auto located = store.locate(memory_id);
    require(located.ok(), "locate archived record");
    require(located.value.lifecycle_status == "archived", "located record is archived");
    auto search = store.search("replacement payload");
    require(search.ok(), "search after archive");
    for (const auto& hit : search.value.hits)
        require(hit.record.system.memory_id != memory_id, "archived record is excluded from search");

    auto removed = store.remove(memory_id);
    require(removed.ok(), "remove archived record: " + removed.error_message);
    require(removed.value.memory_id == memory_id, "remove identifies record");
    require(removed.value.previous_status == "archived" && removed.value.new_status == "removed",
            "remove reports archived-to-removed transition");
    require(!store.get(memory_id).ok(), "removed record is unavailable through get");
}

void test_supersede_replaces_active_record_and_links_chain() {
    TempDir tmp;
    MemoriaConfig config;
    config.storage_dir = tmp.path.string();
    config.fingerprint_policy = FingerprintMismatchPolicy::LexicalFallback;
    MemoriaStore store;
    require(store.open(config).ok(), "open store for supersede");

    const Json original{{"llm_content", {{"text", "old fact"}}}};
    auto added = store.add("atomic.fact", original);
    require(added.ok(), "add original record: " + added.error_message);

    const Json replacement{{"llm_content", {{"text", "new fact"}}}};
    auto superseded = store.supersede(added.value.system.memory_id, replacement);
    require(superseded.ok(), "supersede original record: " + superseded.error_message);
    const auto new_id = superseded.value.new_record.system.memory_id;
    const auto old_id = added.value.system.memory_id;
    require(!new_id.empty() && new_id != old_id, "replacement has a distinct memory id");
    require(superseded.value.new_record.system.lifecycle_status == "active", "replacement is active");
    require(superseded.value.superseded_record.system.memory_id == old_id, "result identifies superseded record");
    require(superseded.value.superseded_record.system.lifecycle_status == "superseded",
            "old record transitions to superseded");

    auto old_record = store.get(old_id);
    require(old_record.ok() && old_record.value.system.lifecycle_status == "superseded",
            "stored old record is superseded");
    auto by_new_id = store.get_supersede_chain(new_id);
    require(by_new_id.ok(), "read supersede chain from replacement");
    bool new_to_old = false;
    for (const auto& edge : by_new_id.value.edges)
        if (edge.relation == RelationType::Supersedes && edge.source_id == new_id && edge.target_id == old_id)
            new_to_old = true;
    require(new_to_old, "supersede graph edge points from replacement to old record");
    auto chain = store.get_supersede_chain(old_id);
    require(chain.ok(), "read supersede chain");
    bool linked = false;
    for (const auto& edge : chain.value.edges)
        if (edge.relation == RelationType::Supersedes && edge.source_id == new_id && edge.target_id == old_id)
            linked = true;
    require(linked, "supersede graph contains replacement-to-old edge");
}

void test_cross_sector_overwrite_and_supersede_depth_chain() {
    TempDir tmp;
    auto emb = std::make_shared<MockMemoriaEmbedder>();
    MemoriaConfig cfg;
    cfg.storage_dir = tmp.path.string();
    cfg.supersede_archive_depth = 2;

    MemoriaStore store;
    require(store.open(cfg, emb).ok(), "open");
    const auto payload = [](const std::string& text) {
        return Json{{"metadata", {{"topic_id", "T-1"}, {"entities", {"h-csr"}}}},
                    {"llm_content", {{"topic_label", "LAM"}, {"text", text}}}};
    };
    auto added = store.add("atomic.decision", payload("Versi 0 h-csr."));
    require(added.ok(), "add generation 0");
    const auto m1_id = added.value.system.memory_id;

    auto s1 = store.supersede(m1_id, payload("Versi 1 h-csr."));
    require(s1.ok() && s1.value.superseded_record.system.supersede_depth == 1 &&
                s1.value.superseded_record.system.lifecycle_status == "superseded",
            "generation 1 depth and lifecycle");
    auto s2 = store.supersede(s1.value.new_record.system.memory_id, payload("Versi 2 h-csr."));
    require(s2.ok(), "generation 2");
    auto s3 = store.supersede(s2.value.new_record.system.memory_id, payload("Versi 3 h-csr."));
    require(s3.ok() && s3.value.auto_archived_ids.size() == 1 &&
                s3.value.auto_archived_ids[0] == m1_id,
            "generation older than archive depth is archived");

    auto chain = store.get_supersede_chain(s3.value.new_record.system.memory_id, 5);
    require(chain.ok(), "read supersede chain from newest record");
    require(chain.value.nodes.size() == 3,
            "supersede chain contains three ancestors; got " + std::to_string(chain.value.nodes.size()));

    const std::string latest = s3.value.new_record.system.memory_id;
    auto overwritten = store.overwrite(latest, payload("Fakta final h-csr."), "atomic.fact");
    require(overwritten.ok() && overwritten.value.system.sector_id == "fact",
            "overwrite moves record to fact sector");
    auto location = store.locate(latest);
    require(location.ok() && location.value.sector_id == "fact", "locator follows moved record");
    auto source_shard_records = store.list_sector("decision");
    require(source_shard_records.ok(), "list source sector after cross-sector overwrite");
    for (const auto& record : source_shard_records.value)
        require(record.system.memory_id != latest, "cross-sector overwrite removes old shard copy");
    auto search = store.search("Fakta final h-csr");
    require(search.ok() && !search.value.hits.empty() && search.value.hits[0].sector_id == "fact",
            "search finds moved record in fact sector");
}

void test_runtime_pin_unpin_anchor_scope_and_multispace() {
    TempDir tmp;
    auto emb = std::make_shared<MockMemoriaEmbedder>();
    MemoriaConfig cfg;
    cfg.storage_dir = (tmp.path / "ms").string();
    cfg.index_namespace_by_fingerprint = true;
    cfg.embedding_prompt = EmbeddingPromptProfile::none(0);

    {
        MemoriaStore store;
        require(store.open(cfg, emb).ok(), "open multi-space none");

        int pin_events = 0;
        store.subscribe_events([&](const ChangeEvent& ev) {
            if (ev.kind == EventKind::SectorPinChanged) ++pin_events;
        });

        auto a = store.add("atomic.decision", Json{
            {"metadata", {{"topic_id", "T-A"}}},
            {"llm_content", {{"text", "Anchor konteks 8192."}}}
        });
        auto b = store.add("atomic.fact", Json{
            {"metadata", {{"topic_id", "T-A"}}},
            {"llm_content", {{"text", "Dependensi sqlite mlock."}}}
        });
        auto unrelated = store.add("atomic.fact", Json{
            {"metadata", {{"topic_id", "T-Z"}}},
            {"llm_content", {{"text", "Unrelated sqlite mlock."}}}
        });
        require(a.ok() && b.ok() && unrelated.ok(), "add anchor and fact fixtures");

        require(store.link(a.value.system.memory_id, b.value.system.memory_id,
                           RelationType::DependsOn).ok(), "link anchor to fact");

        SearchQuery aq;
        aq.top_k = 5;
        aq.anchor_scope.anchor_ids = {a.value.system.memory_id};
        aq.anchor_scope.relations = {RelationType::DependsOn};
        auto ares = store.search("sqlite mlock", aq);
        require(ares.ok() && ares.value.anchor_scope_applied && ares.value.hits.size() == 1 &&
                    ares.value.hits[0].record.system.memory_id == b.value.system.memory_id &&
                    ares.value.hits[0].anchor_trace.has_value(),
                "AnchorScope isolates associated neighbor with trace");

        auto anchor_only = store.search_by_anchor(aq);
        require(anchor_only.ok() && anchor_only.value.hits.size() == 1,
                "search_by_anchor returns associated neighbor without embedding");

        require(store.pin_sector("fact").ok(), "pin fact sector");
        auto pinned = store.get(b.value.system.memory_id);
        require(pinned.ok() && pinned.value.system.is_resident_ram, "fact becomes resident in RAM");
        require(store.unpin_sector("fact").ok(), "unpin fact sector");
        auto unpinned = store.get(b.value.system.memory_id);
        require(unpinned.ok() && !unpinned.value.system.is_resident_ram,
                "fact is evicted from RAM after unpin");
        require(pin_events == 2, "SectorPinChanged emitted for pin and unpin");
        require(store.flush().ok(), "flush multi-space store");
    }

    cfg.embedding_prompt = EmbeddingPromptProfile::embedding_gemma2(4);
    cfg.fingerprint_policy = FingerprintMismatchPolicy::AutoRebuild;
    {
        MemoriaStore store;
        require(store.open(cfg, emb).ok(), "open multi-space Gemma2 MRL 4d");
        auto result = store.search("sqlite mlock");
        require(result.ok() && !result.value.hits.empty(), "rebuilt multi-space index remains searchable");
    }
}

void test_reranker_invoked_in_ambiguous_zone() {
    TempDir tmp;
    auto emb = std::make_shared<MockMemoriaEmbedder>();
    MemoriaConfig cfg;
    cfg.storage_dir = tmp.path.string();
    cfg.recall.ambiguous_low = 0.10f;
    cfg.recall.ambiguous_high = 1.00f;

    MemoriaStore store;
    require(store.open(cfg, emb).ok(), "open store for ambiguous-zone reranker test");
    auto reranker = std::make_shared<MockReranker>();
    store.set_reranker(reranker);
    auto added = store.add("atomic.fact", Json{
        {"metadata", {{"topic_id", "T-1"}}},
        {"llm_content", {{"text", "Konteks 8192 ditetapkan untuk proyek."}}}
    });
    auto tied = store.add("atomic.fact", Json{
        {"metadata", {{"topic_id", "T-1"}}},
        {"llm_content", {{"text", "Konteks 8192 dikonfirmasi untuk proyek."}}}
    });
    require(added.ok() && tied.ok(), "add tied ambiguous-zone candidates");

    RecallRequest request;
    request.profile = RecallProfile::FactVerification;
    request.query_text = "Konteks 8192";
    auto result = store.recall(request);
    require(result.ok(), "recall ambiguous-zone candidate");
    require(reranker->calls.load() == 1 && result.value.telemetry.reranker_invoked,
            "reranker is invoked for ambiguous candidate");
    require(result.value.grounding.status == GroundingStatus::Grounded,
            "reranked candidate provides grounded evidence");
}

void test_reranker_ambiguous_gate_positive_and_negative_control() {
    TempDir tmp;
    auto emb = std::make_shared<MockMemoriaEmbedder>();
    MemoriaConfig cfg;
    cfg.storage_dir = tmp.path.string();
    cfg.recall.ambiguous_low = 0.35f;
    cfg.recall.ambiguous_high = 0.72f;
    cfg.recall.min_semantic_gate = 0.20f;
    cfg.recall.min_grounding_score = 0.40f;

    MemoriaStore store;
    require(store.open(cfg, emb).ok(), "open");
    auto rr = std::make_shared<MockReranker>();
    store.set_reranker(rr);

    require(store.add("instruction.policy", {
        {"metadata", {{"trigger_keys", {"action:danger_op"}}}},
        {"llm_content", {{"title", "Blokir"}, {"text", "Dilarang menjalankan danger_op."}}}
    }).ok(), "add policy");
    require(store.add("atomic.fact", {
        {"metadata", {{"topic_id", "T-CTX"}, {"entities", {"8192"}}}},
        {"llm_content", {{"topic_label", "LAM"}, {"text", "Konteks 8192 jendela 4096 ditetapkan."}}}
    }).ok(), "add first fact");
    // The deterministic mock embedder gives both facts equal semantic scores. That
    // creates a real close-score ambiguity when the configured interval includes them.
    require(store.add("atomic.fact", {
        {"metadata", {{"topic_id", "T-CTX"}, {"entities", {"8192"}}}},
        {"llm_content", {{"topic_label", "LAM"}, {"text", "Konteks 8192 jendela 4096 dikonfirmasi."}}}
    }).ok(), "add second fact for peak-separation control");

    {
        RecallRequest blk;
        blk.profile = RecallProfile::ActionPreflight;
        blk.trigger_keys = {"action:danger_op"};
        blk.query_text = "Konteks 8192";
        auto r = store.recall(blk);
        require(r.ok() && r.value.grounding.status == GroundingStatus::BlockedByPolicy &&
                !r.value.telemetry.reranker_invoked && rr->calls.load() == 0,
                "BlockedByPolicy must never invoke reranker");
    }
    {
        RecallRequest confident;
        confident.profile = RecallProfile::FactVerification;
        confident.query_text = "Konteks 8192 jendela 4096";
        confident.allow_iterative_fallback = false;
        confident.include_triggers = false;
        confident.sectors = {"fact"};
        auto r = store.recall(confident);
        require(r.ok(), "confident recall succeeds");
        require(r.value.grounding.status == GroundingStatus::Grounded,
                std::string("confident result should be Grounded, got ") + grounding_status_name(r.value.grounding.status));
        require(!r.value.hits.empty(), "confident result has a hit");
        require(r.value.hits[0].score > cfg.recall.ambiguous_high,
                "confident hit score exceeds ambiguous_high; got " + std::to_string(r.value.hits[0].score));
        require(!r.value.telemetry.reranker_invoked && rr->calls.load() == 0,
                "high-confidence result skips reranker");
    }
    {
        RecallConfig ambiguous = store.recall_config();
        ambiguous.ambiguous_low = 0.50f;
        ambiguous.ambiguous_high = 1.00f;
        store.set_recall_config(ambiguous);

        RecallRequest request;
        request.profile = RecallProfile::FactVerification;
        request.query_text = "Konteks 8192 jendela 4096";
        request.allow_iterative_fallback = false;
        request.include_triggers = false;
        request.sectors = {"fact"};
        auto r = store.recall(request);
        require(r.ok() && r.value.telemetry.reranker_invoked && rr->calls.load() == 1 &&
                r.value.grounding.status == GroundingStatus::Grounded,
                "ambiguous candidate must invoke reranker exactly once and remain grounded");
    }
}

void test_unlink_rebuild_reentrant_events_and_multispace_dirs() {
    TempDir tmp;
    auto emb = std::make_shared<MockMemoriaEmbedder>();
    MemoriaConfig cfg;
    cfg.storage_dir = (tmp.path / "ms_iso").string();
    cfg.index_namespace_by_fingerprint = true;
    cfg.embedding_prompt = EmbeddingPromptProfile::none(0);

    std::string hash_none;
    std::string hash_gemma;
    {
        MemoriaStore store;
        require(store.open(cfg, emb).ok(), "open none");
        int unlink_events = 0;
        int rebuild_events = 0;
        bool unlink_reentered = false;
        bool rebuild_reentered = false;
        std::vector<std::thread> probes;
        store.subscribe_events([&](const ChangeEvent& ev) {
            if (ev.kind != EventKind::Unlinked && ev.kind != EventKind::IndexRebuilt) return;
            std::promise<bool> promise;
            auto completed = promise.get_future();
            probes.emplace_back([&store, p = std::move(promise)]() mutable {
                const auto stats = store.stats();
                p.set_value(stats.total_records > 0);
            });
            const bool ready_during_callback =
                completed.wait_for(std::chrono::milliseconds(200)) == std::future_status::ready;
            const bool readable = ready_during_callback && completed.get();
            if (ev.kind == EventKind::Unlinked) {
                ++unlink_events;
                unlink_reentered = readable;
            } else {
                ++rebuild_events;
                rebuild_reentered = readable;
            }
        });

        auto a = store.add("atomic.fact", {{"llm_content", {{"text", "Fakta A h-csr."}}}}).value;
        auto b = store.add("atomic.fact", {{"llm_content", {{"text", "Fakta B h-csr."}}}}).value;
        require(store.link(a.system.memory_id, b.system.memory_id, RelationType::Contradicts).ok(), "link");
        require(store.unlink(a.system.memory_id, b.system.memory_id, RelationType::Contradicts).ok(), "unlink");

        require(store.rebuild_search_index().ok(), "rebuild_search_index");
        for (auto& probe : probes) if (probe.joinable()) probe.join();
        require(unlink_events == 1 && unlink_reentered, "Unlinked event is re-entrant and lock-free");
        require(rebuild_events == 1 && rebuild_reentered, "IndexRebuilt event is re-entrant and lock-free");

        hash_none = FingerprintGuard::short_space_hash(
            emb->effective_identity(), cfg.vector_precision, cfg.distance_metric);
        require(store.flush().ok(), "flush none");
    }

    cfg.embedding_prompt = EmbeddingPromptProfile::embedding_gemma2(4);
    cfg.fingerprint_policy = FingerprintMismatchPolicy::AutoRebuild;
    {
        MemoriaStore store;
        require(store.open(cfg, emb).ok(), "open gemma2 multi-space");
        hash_gemma = FingerprintGuard::short_space_hash(
            emb->effective_identity(), cfg.vector_precision, cfg.distance_metric);
        require(store.add("atomic.fact", {{"llm_content", {{"text", "Fakta C."}}}}).ok(),
                "write vector in second space");
        require(store.flush().ok(), "flush gemma2");
    }

    const auto storage_root = tmp.path / "ms_iso";
    const auto index_root = storage_root / "sectors" / "fact" / "vectors";
    require(hash_gemma != hash_none, "distinct embedding-space hashes");
    require(std::filesystem::is_regular_file(index_root / hash_none / "vectors.sqlite") &&
            std::filesystem::is_regular_file(index_root / hash_gemma / "vectors.sqlite"),
            "both fingerprint namespace directories exist side-by-side");
    require(std::filesystem::is_regular_file(storage_root / "lexical" / "lexical.sqlite"),
            "shared lexical index remains outside fingerprint-specific vector directories");
}

void test_ephemeral_residency_is_not_persisted() {
    TempDir tmp;
    MemoriaConfig config;
    config.storage_dir = tmp.path.string();
    config.fingerprint_policy = FingerprintMismatchPolicy::LexicalFallback;
    SectorSpec ephemeral;
    ephemeral.sector_id = "fact";
    ephemeral.residency = ResidencyTier::EphemeralRam;
    ephemeral.searchable = true;
    ephemeral.explicitly_declared = true;
    config.sector_overrides.push_back(ephemeral);

    MemoriaStore store;
    auto opened = store.open(config);
    require(opened.ok(), "open store for ephemeral residency: " + opened.error_message);
    auto added = store.add("atomic.fact", Json{{"llm_content", {{"text", "temporary only"}}}});
    require(added.ok(), "add ephemeral record: " + added.error_message);
    const auto memory_id = added.value.system.memory_id;
    require(store.get(memory_id).ok(), "ephemeral record is available in RAM");
    require(store.stats().ephemeral_records_count == 1, "ephemeral record is counted in RAM");

    store.close();
    require(store.open(config).ok(), "reopen store after ephemeral write");
    require(!store.locate(memory_id).ok(), "ephemeral record leaves no persistent coordinator row");
}

void test_contradiction_link_updates_conflict_flags_without_embedding() {
    TempDir tmp;
    MemoriaConfig config;
    config.storage_dir = tmp.path.string();
    config.fingerprint_policy = FingerprintMismatchPolicy::LexicalFallback;
    MemoriaStore store;
    require(store.open(config).ok(), "open store for conflict synchronization");
    auto first = store.add("atomic.fact", Json{{"llm_content", {{"text", "claim A"}}}});
    auto second = store.add("atomic.fact", Json{{"llm_content", {{"text", "claim B"}}}});
    require(first.ok() && second.ok(), "add contradictory records without embedder");

    auto linked = store.link(first.value.system.memory_id, second.value.system.memory_id,
                             RelationType::Contradicts);
    require(linked.ok(), "link contradictory records");
    auto first_after = store.get(first.value.system.memory_id);
    auto second_after = store.get(second.value.system.memory_id);
    require(first_after.ok() && second_after.ok(), "read conflict endpoints after link");
    require(first_after.value.system.has_conflict && second_after.value.system.has_conflict,
            "both endpoint records reflect synchronized conflict flags");

    auto unlinked = store.unlink(first.value.system.memory_id, second.value.system.memory_id,
                                 RelationType::Contradicts);
    require(unlinked.ok(), "unlink contradictory records");
    first_after = store.get(first.value.system.memory_id);
    second_after = store.get(second.value.system.memory_id);
    require(first_after.ok() && second_after.ok(), "read conflict endpoints after unlink");
    require(!first_after.value.system.has_conflict && !second_after.value.system.has_conflict,
            "removing last contradiction clears both conflict flags");
}

void test_cold_episode_uses_its_policy_lifecycle_status() {
    TempDir tmp;
    MemoriaConfig config;
    config.storage_dir = tmp.path.string();
    config.fingerprint_policy = FingerprintMismatchPolicy::LexicalFallback;
    MemoriaStore store;
    require(store.open(config).ok(), "open store for cold episode residency");
    auto episode = store.add("episode", Json{
        {"metadata", {{"topic_id", "phase-3b"}, {"source_turns", {{"from_turn", 1}, {"to_turn", 2}}}}},
        {"llm_content", {{"time_label", "now"}, {"title", "test episode"}, {"summary", "cold storage lifecycle"}}}
    });
    require(episode.ok(), "add cold episode: " + episode.error_message);
    require(episode.value.system.residency == ResidencyTier::Cold, "episode uses Cold residency");
    require(episode.value.system.lifecycle_status == "active_deep", "episode uses active_deep policy status");
    auto location = store.locate(episode.value.system.memory_id);
    require(location.ok() && location.value.lifecycle_status == "active_deep",
            "coordinator preserves the episode lifecycle status");
}

void test_event_callback_can_reenter_store_without_deadlock() {
    TempDir tmp;
    MemoriaConfig config;
    config.storage_dir = tmp.path.string();
    config.fingerprint_policy = FingerprintMismatchPolicy::LexicalFallback;
    MemoriaStore store;
    require(store.open(config).ok(), "open store for event callback test");

    std::promise<bool> read_promise;
    auto read_future = read_promise.get_future();
    std::atomic<bool> read_completed_before_callback_return{false};
    store.subscribe_events([&](const ChangeEvent& event) {
        if (event.kind != EventKind::Added) return;
        std::thread([&store, id = event.memory_id, promise = std::move(read_promise)]() mutable {
            promise.set_value(store.get(id).ok());
        }).detach();
        read_completed_before_callback_return.store(
            read_future.wait_for(std::chrono::milliseconds(200)) == std::future_status::ready);
    });

    auto added = store.add("atomic.fact", Json{{"llm_content", {{"text", "event reentrancy"}}}});
    require(added.ok(), "add record with reentrant event callback");
    require(read_future.wait_for(std::chrono::seconds(5)) == std::future_status::ready,
            "event callback read eventually completes");
    require(read_future.get(), "event callback can read emitted record");
    require(read_completed_before_callback_return.load(),
            "event callback read completes before callback returns");
}

void test_recall_frame_cache_sets_hit_flag_and_preserves_result() {
    TempDir tmp;
    MemoriaConfig config;
    config.storage_dir = tmp.path.string();
    config.fingerprint_policy = FingerprintMismatchPolicy::LexicalFallback;
    MemoriaStore store;
    require(store.open(config).ok(), "open store for recall frame cache test");
    auto added = store.add("atomic.fact", Json{{"llm_content", {{"text", "distinctive cached recall phrase"}}}});
    require(added.ok(), "add cached recall fixture");

    RecallRequest request;
    request.query_text = "distinctive cached recall phrase";
    const auto first = store.recall_for_scope("cache-flag-scope", request);
    require(first.ok(), "initial scoped recall succeeds");
    require(!first.value.telemetry.frame_cache_hit, "initial scoped recall reports cache miss");
    require(!first.value.hits.empty(), "initial scoped recall returns fixture hit");

    const auto second = store.recall_for_scope("cache-flag-scope", request);
    require(second.ok(), "cached scoped recall succeeds");
    require(second.value.telemetry.frame_cache_hit, "cached scoped recall reports cache hit");
    require(second.value.hits.size() == first.value.hits.size(), "cached recall preserves hit count");
    require(second.value.hits.front().record.system.memory_id ==
                first.value.hits.front().record.system.memory_id,
            "cached recall preserves its result records");

    store.set_recall_config(store.recall_config());
    const auto refreshed = store.recall_for_scope("cache-flag-scope", request);
    require(refreshed.ok(), "scoped recall succeeds after cache invalidation");
    require(!refreshed.value.telemetry.frame_cache_hit, "invalidated scoped recall reports cache miss");
}

void test_recall_empty_store_is_well_formed() {
    TempDir tmp;
    MemoriaConfig config;
    config.storage_dir = tmp.path.string();
    config.fingerprint_policy = FingerprintMismatchPolicy::LexicalFallback;
    MemoriaStore store;
    require(store.open(config).ok(), "open empty store");
    auto result = store.recall(RecallRequest{});
    require(result.ok(), "recall on empty store succeeds");
    require(result.value.hits.empty(), "empty store has no recall hits");
    require(result.value.grounding.status == GroundingStatus::Empty,
            "empty store reports Empty grounding status");
}
} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"open, flush, close, and reopen", test_store_opens_flushes_and_reopens},
        {"capacity-rejected records queue and retry after restart", test_capacity_rejected_record_is_queued_and_indexed_after_restart},
        {"empty recall is well formed", test_recall_empty_store_is_well_formed},
        {"CRUD add, overwrite, archive, and remove", test_crud_add_overwrite_archive_and_remove},
        {"supersede replaces active record and links chain", test_supersede_replaces_active_record_and_links_chain},
        {"cross-sector overwrite and supersede depth chain", test_cross_sector_overwrite_and_supersede_depth_chain},
        {"runtime pin/unpin, anchor scope, and multi-space", test_runtime_pin_unpin_anchor_scope_and_multispace},
        {"reranker invoked in ambiguous zone", test_reranker_invoked_in_ambiguous_zone},
        {"reranker ambiguous gate positive and negative control", test_reranker_ambiguous_gate_positive_and_negative_control},
        {"unlink/rebuild reentrant events and multi-space directories", test_unlink_rebuild_reentrant_events_and_multispace_dirs},
        {"ephemeral residency is not persisted", test_ephemeral_residency_is_not_persisted},
        {"contradiction conflict flags synchronize without embedding", test_contradiction_link_updates_conflict_flags_without_embedding},
        {"cold episode uses its policy lifecycle status", test_cold_episode_uses_its_policy_lifecycle_status},
        {"event callback can reenter store without deadlock", test_event_callback_can_reenter_store_without_deadlock},
        {"recall frame cache sets hit flag and preserves result", test_recall_frame_cache_sets_hit_flag_and_preserves_result},
        {"add embedding does not hold store lock", test_add_embedding_does_not_hold_store_lock},
        {"overwrite embedding does not hold store lock", test_overwrite_embedding_does_not_hold_store_lock},
        {"supersede embedding does not hold store lock", test_supersede_embedding_does_not_hold_store_lock},
        {"search reranker does not hold store lock", test_search_reranker_does_not_hold_store_lock},
        {"recall embedding does not hold store lock", test_recall_embedding_does_not_hold_store_lock},
        {"recall reranker does not hold store lock", test_recall_reranker_does_not_hold_store_lock},
    };
    int failed = 0;
    for (const auto& [name, test] : suite) {
        try { test(); std::cout << "[PASS] " << name << '\n'; }
        catch (const std::exception& e) { ++failed; std::cout << "[FAIL] " << name << " -> " << e.what() << '\n'; }
    }
    std::cout << suite.size() - static_cast<size_t>(failed) << " PASS, " << failed << " FAIL\n";
    return failed == 0 ? 0 : 1;
}
