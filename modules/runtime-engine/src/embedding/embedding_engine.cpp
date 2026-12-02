#include "embedding/embedding_engine.hpp"
#include "model/tokenizer.hpp"

#include "llama.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <sstream>
#include <thread>

namespace simulacrum::engine {

namespace {

std::string embedding_preprocessing_fingerprint(const EmbeddingRequest& request) {
    std::vector<std::string> variable_names;
    variable_names.reserve(request.variables.size());
    for (const auto& variable : request.variables) variable_names.push_back(variable.first);
    std::sort(variable_names.begin(), variable_names.end());

    uint64_t hash = 14695981039346656037ull;
    auto add = [&hash](const std::string& value) {
        for (unsigned char c : value) {
            hash ^= c;
            hash *= 1099511628211ull;
        }
        hash ^= 0xff;
        hash *= 1099511628211ull;
    };
    add("runtime-engine-embedding-preprocess-v1");
    add(request.prompt);
    for (const auto& name : variable_names) add(name);

    std::ostringstream out;
    out << "runtime-engine-embedding-preprocess-v1:" << std::hex << hash;
    return out.str();
}

EmbeddingPooling embedding_pooling_from_llama(enum llama_pooling_type pooling) {
    switch (pooling) {
        case LLAMA_POOLING_TYPE_NONE: return EmbeddingPooling::None;
        case LLAMA_POOLING_TYPE_MEAN: return EmbeddingPooling::Mean;
        case LLAMA_POOLING_TYPE_CLS:  return EmbeddingPooling::Cls;
        case LLAMA_POOLING_TYPE_LAST: return EmbeddingPooling::Last;
        case LLAMA_POOLING_TYPE_RANK: return EmbeddingPooling::Rank;
        default: return EmbeddingPooling::Unspecified;
    }
}

void l2_normalize(std::vector<float>& values) {
    float norm = 0.0f;
    for (float v : values) norm += v * v;
    norm = std::sqrt(norm);
    if (norm > 1e-10f) {
        for (float& v : values) v /= norm;
    }
}

size_t resolve_max_batch_seqs(const EmbeddingSession& session, const EngineConfig& engine_cfg) {
    size_t cfg_bs = session.config.processing.batch_size > 0
                        ? static_cast<size_t>(session.config.processing.batch_size)
                        : 16;
    if (engine_cfg.batch_pool.enabled && engine_cfg.batch_pool.embedding_batch_size > 0) {
        cfg_bs = std::min<size_t>(cfg_bs, engine_cfg.batch_pool.embedding_batch_size);
    }
    const size_t ctx_seq = session.context ? static_cast<size_t>(session.context->n_seq_max()) : 1;
    return std::max<size_t>(1, std::min(cfg_bs, ctx_seq));
}

size_t resolve_cache_cap(const EngineConfig& engine_cfg) {
    return engine_cfg.batch_pool.enabled ? engine_cfg.batch_pool.embedding_cache_size : 0;
}

struct EmbeddingUseGuard {
    std::shared_ptr<EmbeddingSession> s;
    explicit EmbeddingUseGuard(std::shared_ptr<EmbeddingSession> sess) : s(std::move(sess)) {
        if (s) s->active_users.fetch_add(1, std::memory_order_acq_rel);
    }
    ~EmbeddingUseGuard() {
        if (s) s->active_users.fetch_sub(1, std::memory_order_acq_rel);
    }
};

} // anonymous namespace

bool EmbeddingEngine::try_cache_get(EmbeddingSession& session,
                                    const std::string& key,
                                    std::vector<float>& out_vec) {
    std::lock_guard<std::mutex> lock(session.cache_mutex);
    auto it = session.lru_map.find(key);
    if (it == session.lru_map.end()) return false;
    session.lru_list.splice(session.lru_list.begin(), session.lru_list, it->second);
    out_vec = it->second->second;
    return true;
}

void EmbeddingEngine::cache_put(EmbeddingSession& session,
                                const std::string& key,
                                const std::vector<float>& vec,
                                size_t capacity) {
    if (capacity == 0) return;
    std::lock_guard<std::mutex> lock(session.cache_mutex);
    auto it = session.lru_map.find(key);
    if (it != session.lru_map.end()) {
        it->second->second = vec;
        session.lru_list.splice(session.lru_list.begin(), session.lru_list, it->second);
        return;
    }
    while (session.lru_list.size() >= capacity) {
        const auto& last = session.lru_list.back();
        session.lru_map.erase(last.first);
        session.lru_list.pop_back();
    }
    session.lru_list.emplace_front(key, vec);
    session.lru_map[key] = session.lru_list.begin();
}

void EmbeddingEngine::execute_batch_locked(
        EmbeddingSession& session,
        std::vector<std::shared_ptr<PendingEmbedItem>>& batch,
        size_t max_batch_seqs,
        size_t cache_capacity) {
    if (batch.empty()) return;

    if (!session.valid()) {
        for (auto& it : batch) {
            it->promise.set_value(
                Result<EmbeddingResult>::error(session.load_status, session.load_error));
        }
        return;
    }

    session.last_used = std::chrono::steady_clock::now();
    const int n_embd = session.embedding_dimension;
    if (n_embd <= 0) {
        for (auto& it : batch) {
            it->promise.set_value(Result<EmbeddingResult>::error(
                OperationStatus::ErrorEmbeddingNotSupported,
                "Model melaporkan dimensi embedding yang tidak valid"));
        }
        return;
    }

    struct ReadyItem {
        std::shared_ptr<PendingEmbedItem> pending;
        std::vector<int32_t>              tokens;
    };

    std::vector<ReadyItem> to_decode;
    to_decode.reserve(batch.size());
    Tokenizer tok(session.model);

    // 1. Cek cache & tokenisasi tiap item (error terisolasi per item)
    for (auto& item : batch) {
        if (!item->request.valid()) {
            item->promise.set_value(Result<EmbeddingResult>::error(
                OperationStatus::ErrorInvalidConfig, "Text tidak boleh kosong"));
            continue;
        }

        if (cache_capacity > 0) {
            std::vector<float> cached;
            if (try_cache_get(session, item->rendered_text, cached)) {
                EmbeddingResult res;
                res.values    = std::move(cached);
                res.dimension = n_embd;
                res.identity  = session.identity;
                res.identity.preprocessing_version = embedding_preprocessing_fingerprint(item->request);
                item->promise.set_value(Result<EmbeddingResult>::success(std::move(res)));
                continue;
            }
        }

        auto tokens = tok.tokenize(item->rendered_text, true, true);
        if (tokens.empty()) {
            item->promise.set_value(Result<EmbeddingResult>::error(
                OperationStatus::ErrorInternal, "Tokenisasi embedding 0 token"));
            continue;
        }
        if (tokens.size() > session.config.model.n_ctx) {
            item->promise.set_value(Result<EmbeddingResult>::error(
                OperationStatus::ErrorTokenLimit,
                "Embedding input has " + std::to_string(tokens.size()) +
                " tokens, exceeding model.n_ctx=" +
                std::to_string(session.config.model.n_ctx) +
                "; input was not truncated"));
            continue;
        }
        if (tokens.size() > session.config.model.n_batch) {
            item->promise.set_value(Result<EmbeddingResult>::error(
                OperationStatus::ErrorTokenLimit,
                "Embedding input has " + std::to_string(tokens.size()) +
                " tokens, exceeding model.n_batch=" +
                std::to_string(session.config.model.n_batch) +
                "; encoder pooling requires the complete sequence in one decode, input was not truncated"));
            continue;
        }

        to_decode.push_back({item, std::move(tokens)});
    }

    if (to_decode.empty()) return;

    auto decode_single_item = [&](ReadyItem& ri) {
        const int32_t st = session.context->decode_embedding(ri.tokens);
        if (st != 0) {
            if (st == 1) {
                ri.pending->promise.set_value(Result<EmbeddingResult>::error(
                    OperationStatus::ErrorTokenLimit,
                    "Embedding batch does not fit the context KV cache; reduce input tokens or increase model.n_ctx"));
            } else {
                ri.pending->promise.set_value(Result<EmbeddingResult>::error(
                    OperationStatus::ErrorInternal,
                    "llama_decode failed for embedding input (status " + std::to_string(st) + ")"));
            }
            return;
        }

        const float* embd = llama_get_embeddings_seq(session.context->raw_ctx(), 0);
        if (!embd) {
            ri.pending->promise.set_value(Result<EmbeddingResult>::error(
                OperationStatus::ErrorEmbeddingNotSupported,
                "Model/context tidak menghasilkan embedding sequence; pastikan model mendukung pooling untuk embedding"));
            return;
        }

        EmbeddingResult res;
        res.values.assign(embd, embd + n_embd);
        if (session.config.embedding.normalize) l2_normalize(res.values);
        if (cache_capacity > 0) cache_put(session, ri.pending->rendered_text, res.values, cache_capacity);

        res.dimension = n_embd;
        res.identity  = session.identity;
        res.identity.preprocessing_version = embedding_preprocessing_fingerprint(ri.pending->request);
        ri.pending->promise.set_value(Result<EmbeddingResult>::success(std::move(res)));
    };

    const size_t token_budget = std::min<size_t>(session.config.model.n_batch, session.config.model.n_ctx);
    const size_t seq_cap = std::max<size_t>(1, max_batch_seqs);

    // 2. Pack ke micro-batch multi-sequence (1× llama_decode per micro-batch)
    size_t idx = 0;
    while (idx < to_decode.size()) {
        size_t end = idx;
        size_t sum_tokens = 0;
        while (end < to_decode.size() && (end - idx) < seq_cap) {
            const size_t tlen = to_decode[end].tokens.size();
            if (end > idx && sum_tokens + tlen > token_budget) break;
            sum_tokens += tlen;
            ++end;
        }

        const size_t count = end - idx;
        if (count == 1) {
            decode_single_item(to_decode[idx]);
            idx = end;
            continue;
        }

        std::vector<std::vector<int32_t>> seqs;
        seqs.reserve(count);
        for (size_t k = idx; k < end; ++k) seqs.push_back(to_decode[k].tokens);

        const int32_t st = session.context->decode_embedding_batch(seqs);
        bool all_ok = (st == 0);
        std::vector<const float*> ptrs(count, nullptr);
        if (all_ok) {
            llama_context* raw_ctx = session.context->raw_ctx();
            for (size_t s = 0; s < count; ++s) {
                ptrs[s] = llama_get_embeddings_seq(raw_ctx, static_cast<llama_seq_id>(s));
                if (!ptrs[s]) {
                    all_ok = false;
                    break;
                }
            }
        }

        if (all_ok) {
            for (size_t s = 0; s < count; ++s) {
                auto& ri = to_decode[idx + s];
                EmbeddingResult res;
                res.values.assign(ptrs[s], ptrs[s] + n_embd);
                if (session.config.embedding.normalize) l2_normalize(res.values);
                if (cache_capacity > 0) cache_put(session, ri.pending->rendered_text, res.values, cache_capacity);

                res.dimension = n_embd;
                res.identity  = session.identity;
                res.identity.preprocessing_version = embedding_preprocessing_fingerprint(ri.pending->request);
                ri.pending->promise.set_value(Result<EmbeddingResult>::success(std::move(res)));
            }
        } else {
            // Fallback aman per-sequence bila arsitektur model menolak multi-seq pooling
            for (size_t k = idx; k < end; ++k) {
                decode_single_item(to_decode[k]);
            }
        }

        idx = end;
    }
}

std::vector<std::future<Result<EmbeddingResult>>> EmbeddingEngine::enqueue_and_drive_pool(
        const std::shared_ptr<EmbeddingSession>& session,
        std::vector<std::shared_ptr<PendingEmbedItem>>& items,
        const EngineConfig& engine_cfg,
        bool allow_coalesce_wait) {
    std::vector<std::future<Result<EmbeddingResult>>> futures;
    futures.reserve(items.size());
    for (auto& it : items) futures.push_back(it->promise.get_future());

    const size_t max_seqs  = resolve_max_batch_seqs(*session, engine_cfg);
    const size_t cache_cap = resolve_cache_cap(engine_cfg);

    bool is_leader = false;
    {
        std::unique_lock<std::mutex> lk(session->pool_mutex);
        if (session->pool_shutdown) {
            for (auto& it : items) {
                it->promise.set_value(Result<EmbeddingResult>::error(
                    OperationStatus::ErrorShutdown, "EmbeddingEngine telah di-shutdown"));
            }
            return futures;
        }
        for (auto& it : items) session->pool_queue.push_back(std::move(it));
        if (!session->pool_leader_active) {
            session->pool_leader_active = true;
            is_leader = true;
        } else {
            session->pool_cv.notify_one();
        }
    }

    if (!is_leader) {
        return futures;
    }

    // Leader loop: gabungkan semua request yang datang bersamaan menjadi batch multi-seq
    const uint32_t wait_ms =
        (allow_coalesce_wait && engine_cfg.batch_pool.enabled)
            ? engine_cfg.batch_pool.embedding_coalesce_ms
            : 0;

    bool first_round = true;
    while (true) {
        std::vector<std::shared_ptr<PendingEmbedItem>> drained;
        {
            std::unique_lock<std::mutex> lk(session->pool_mutex);
            if (first_round && wait_ms > 0 && session->pool_queue.size() < max_seqs &&
                !session->pool_shutdown) {
                session->pool_cv.wait_for(
                    lk, std::chrono::milliseconds(wait_ms),
                    [&]() { return session->pool_queue.size() >= max_seqs || session->pool_shutdown; });
            }
            first_round = false;

            if (session->pool_queue.empty()) {
                session->pool_leader_active = false;
                session->pool_cv.notify_all();
                break;
            }

            if (session->pool_shutdown) {
                while (!session->pool_queue.empty()) {
                    auto p = std::move(session->pool_queue.front());
                    session->pool_queue.pop_front();
                    p->promise.set_value(Result<EmbeddingResult>::error(
                        OperationStatus::ErrorShutdown, "EmbeddingEngine telah di-shutdown"));
                }
                session->pool_leader_active = false;
                session->pool_cv.notify_all();
                break;
            }

            const size_t take = std::min(session->pool_queue.size(), max_seqs);
            drained.reserve(take);
            for (size_t i = 0; i < take; ++i) {
                drained.push_back(std::move(session->pool_queue.front()));
                session->pool_queue.pop_front();
            }
        }

        try {
            std::lock_guard<std::mutex> slock(session->mutex);
            execute_batch_locked(*session, drained, max_seqs, cache_cap);
        } catch (const std::exception& e) {
            for (auto& it : drained) {
                try {
                    it->promise.set_value(Result<EmbeddingResult>::error(
                        OperationStatus::ErrorInternal, std::string("Embed failed: ") + e.what()));
                } catch (...) {}
            }
        }
    }

    return futures;
}

Result<EmbeddingResult> EmbeddingEngine::embed(const std::string& config_path,
                                               const EmbeddingRequest& request,
                                               const EngineConfig& engine_cfg) {
    if (!request.valid()) {
        return Result<EmbeddingResult>::error(OperationStatus::ErrorInvalidConfig, "Text tidak boleh kosong");
    }

    try {
        auto session = get_or_create_session(config_path, engine_cfg);
        EmbeddingUseGuard use_guard(session);

        if (!session->valid()) {
            return Result<EmbeddingResult>::error(session->load_status, session->load_error);
        }

        const std::string rendered = request.render();

        // Fast-path LRU cache hit (tanpa antre pool maupun lock llama_decode)
        if (resolve_cache_cap(engine_cfg) > 0) {
            std::vector<float> cached;
            if (try_cache_get(*session, rendered, cached)) {
                EmbeddingResult res;
                res.values    = std::move(cached);
                res.dimension = session->embedding_dimension;
                res.identity  = session->identity;
                res.identity.preprocessing_version = embedding_preprocessing_fingerprint(request);
                return Result<EmbeddingResult>::success(std::move(res));
            }
        }

        auto item = std::make_shared<PendingEmbedItem>();
        item->request       = request;
        item->rendered_text = rendered;

        std::vector<std::shared_ptr<PendingEmbedItem>> items{item};
        auto futs = enqueue_and_drive_pool(session, items, engine_cfg, /*allow_coalesce_wait=*/true);
        return futs[0].get();
    } catch (const std::exception& e) {
        return Result<EmbeddingResult>::error(OperationStatus::ErrorInternal, std::string("Embed failed: ") + e.what());
    }
}

Result<BatchEmbeddingResult> EmbeddingEngine::embed_batch(const std::string& config_path,
                                                          const BatchEmbeddingRequest& request,
                                                          const EngineConfig& engine_cfg) {
    if (!request.valid()) {
        return Result<BatchEmbeddingResult>::error(
            OperationStatus::ErrorInvalidConfig, "BatchEmbeddingRequest tidak boleh kosong");
    }

    try {
        auto session = get_or_create_session(config_path, engine_cfg);
        EmbeddingUseGuard use_guard(session);

        std::vector<std::shared_ptr<PendingEmbedItem>> items;
        items.reserve(request.requests.size());
        for (const auto& req : request.requests) {
            auto p = std::make_shared<PendingEmbedItem>();
            p->request       = req;
            p->rendered_text = req.valid() ? req.render() : std::string{};
            items.push_back(std::move(p));
        }

        auto futs = enqueue_and_drive_pool(session, items, engine_cfg, /*allow_coalesce_wait=*/false);

        BatchEmbeddingResult batch_result;
        batch_result.items.reserve(futs.size());
        for (size_t i = 0; i < futs.size(); ++i) {
            auto res = futs[i].get();
            BatchEmbeddingResult::Item item;
            item.input_index   = i;
            item.status        = res.status;
            item.embedding     = std::move(res.value);
            item.error_message = std::move(res.error_message);
            batch_result.items.push_back(std::move(item));
        }
        return Result<BatchEmbeddingResult>::success(std::move(batch_result));
    } catch (const std::exception& e) {
        return Result<BatchEmbeddingResult>::error(
            OperationStatus::ErrorInternal, std::string("Batch embed failed: ") + e.what());
    }
}

void EmbeddingEngine::preload(const std::string& config_path, const EngineConfig& engine_cfg) {
    (void)get_or_create_session(config_path, engine_cfg);
}

void EmbeddingEngine::evict_idle_models_except(
    const std::unordered_set<std::string>& keep_model_keys,
    size_t max_idle_other_models) {

    std::vector<std::shared_ptr<EmbeddingSession>> evicted;
    {
        std::lock_guard<std::mutex> lock(registry_mutex_);
        std::unordered_set<std::string> kept_idle;

        for (auto it = sessions_.begin(); it != sessions_.end();) {
            auto& sess = it->second;
            if (!sess || !sess->model || sess->is_in_use() || sess.use_count() > 1) {
                ++it;
                continue;
            }
            const std::string mkey = utils::canonical_model_key(sess->model->path());
            if (keep_model_keys.count(mkey)) {
                ++it;
                continue;
            }
            if (kept_idle.count(mkey) || kept_idle.size() < max_idle_other_models) {
                kept_idle.insert(mkey);
                ++it;
                continue;
            }
            evicted.push_back(std::move(sess));
            it = sessions_.erase(it);
        }
    }

    for (auto& sess : evicted) {
        std::lock_guard<std::mutex> s_lock(sess->mutex);
        sess->context.reset();
        sess->model.reset();
    }
}

std::vector<ResidentModelInfo> EmbeddingEngine::resident_models() const {
    std::lock_guard<std::mutex> lock(registry_mutex_);
    std::vector<ResidentModelInfo> out;
    out.reserve(sessions_.size());
    for (const auto& kv : sessions_) {
        const auto& sess = kv.second;
        if (!sess || !sess->model) continue;
        ResidentModelInfo info;
        info.model_key = utils::canonical_model_key(sess->model->path());
        info.modality  = ModelModality::Embedding;
        info.in_use    = sess->is_in_use() || sess.use_count() > 1;
        info.last_used = sess->last_used;
        out.push_back(info);
    }
    return out;
}

void EmbeddingEngine::evict_idle_model(const std::string& model_key) {
    std::vector<std::shared_ptr<EmbeddingSession>> evicted;
    {
        std::lock_guard<std::mutex> lock(registry_mutex_);
        for (auto it = sessions_.begin(); it != sessions_.end();) {
            auto& sess = it->second;
            if (sess && sess->model && !sess->is_in_use() && sess.use_count() <= 1 &&
                utils::canonical_model_key(sess->model->path()) == model_key) {
                evicted.push_back(std::move(sess));
                it = sessions_.erase(it);
                continue;
            }
            ++it;
        }
    }
    for (auto& sess : evicted) {
        std::lock_guard<std::mutex> s_lock(sess->mutex);
        sess->context.reset();
        sess->model.reset();
    }
}

void EmbeddingEngine::shutdown() {
    std::unordered_map<std::string, std::shared_ptr<EmbeddingSession>> old_sessions;
    {
        std::lock_guard<std::mutex> lock(registry_mutex_);
        old_sessions = std::move(sessions_);
    }
    for (auto& kv : old_sessions) {
        if (!kv.second) continue;
        {
            std::lock_guard<std::mutex> plock(kv.second->pool_mutex);
            kv.second->pool_shutdown = true;
            while (!kv.second->pool_queue.empty()) {
                auto p = std::move(kv.second->pool_queue.front());
                kv.second->pool_queue.pop_front();
                p->promise.set_value(Result<EmbeddingResult>::error(
                    OperationStatus::ErrorShutdown, "EmbeddingEngine telah di-shutdown"));
            }
            kv.second->pool_cv.notify_all();
        }
        {
            std::lock_guard<std::mutex> clock(kv.second->cache_mutex);
            kv.second->lru_list.clear();
            kv.second->lru_map.clear();
        }
        {
            std::lock_guard<std::mutex> lock(kv.second->mutex);
            kv.second->context.reset();
            kv.second->model.reset();
        }
    }
}

std::shared_ptr<EmbeddingSession> EmbeddingEngine::get_or_create_session(
        const std::string& config_path,
        const EngineConfig& engine_cfg) {
    std::shared_ptr<EmbeddingSession> session;
    {
        std::lock_guard<std::mutex> lock(registry_mutex_);
        auto it = sessions_.find(config_path);
        if (it != sessions_.end()) {
            session = it->second;
        } else {
            session = std::make_shared<EmbeddingSession>();
            sessions_[config_path] = session;
        }
    }

    if (session->valid() && !session->config_changed()) {
        return session;
    }

    std::lock_guard<std::mutex> lock(session->mutex);
    if (!session->valid() || session->config_changed()) {
        load_session(config_path, *session, engine_cfg);
    }
    return session;
}

void EmbeddingEngine::load_session(const std::string& config_path,
                                   EmbeddingSession& session,
                                   const EngineConfig& engine_cfg) {
    session.context.reset();
    session.model.reset();
    {
        std::lock_guard<std::mutex> clock(session.cache_mutex);
        session.lru_list.clear();
        session.lru_map.clear();
    }
    session.load_status = OperationStatus::ErrorInvalidConfig;
    session.load_error.clear();
    try {
        session.config             = load_embedding_config(config_path);
        session.config_path        = config_path;
        session.config_mtime       = utils::file_mtime(config_path);
        session.config_fingerprint = utils::file_fingerprint(config_path);

        ModelConfig mcfg;
        mcfg.model_path   = session.config.model.path;
        mcfg.n_gpu_layers = 0;
        mcfg.load_mode    = engine_cfg.load_mode;
        mcfg.lazy_mode    = engine_cfg.lazy_mode;

        std::error_code path_error;
        if (!std::filesystem::is_regular_file(mcfg.model_path, path_error)) {
            session.load_status = OperationStatus::ErrorModelNotFound;
            session.load_error  = "Model file is missing or is not a regular file: " + mcfg.model_path;
            return;
        }

        session.model = ModelManager::acquire(mcfg);
        if (!session.model) {
            session.load_status = OperationStatus::ErrorModelLoadFailed;
            session.load_error  = "llama.cpp failed to load model: " + mcfg.model_path;
            return;
        }

        int32_t resolved_threads = 4;
        if (session.config.model.n_threads == "auto" || session.config.model.n_threads.empty()) {
            const unsigned int hw = std::thread::hardware_concurrency();
            resolved_threads = hw > 0 ? static_cast<int32_t>(hw) : 4;
        } else {
            resolved_threads = std::max(1, std::stoi(session.config.model.n_threads));
        }

        uint32_t max_seq = static_cast<uint32_t>(std::max(1, session.config.processing.batch_size));
        if (engine_cfg.batch_pool.enabled && engine_cfg.batch_pool.embedding_batch_size > 0) {
            max_seq = std::max(max_seq, engine_cfg.batch_pool.embedding_batch_size);
        }
        max_seq = std::min<uint32_t>(max_seq, 64u);

        ContextConfig ccfg;
        ccfg.n_ctx           = session.config.model.n_ctx;
        ccfg.n_batch         = session.config.model.n_batch;
        ccfg.n_ubatch        = session.config.model.n_batch;
        ccfg.n_seq_max       = max_seq;
        ccfg.kv_unified      = true;
        ccfg.n_threads       = resolved_threads;
        ccfg.n_threads_batch = resolved_threads;
        ccfg.embeddings      = true;
        ccfg.pooling         = session.config.embedding.pooling == "auto"
                                   ? "unspecified" : session.config.embedding.pooling;

        session.context = std::make_unique<ExecutionContext>(
            session.model, ccfg, SamplerConfig{}, GenerationConfig{});
        if (!session.context->raw_ctx()) {
            session.load_status = OperationStatus::ErrorContextCreateFailed;
            session.load_error  = "Failed to create embedding context for model: " + mcfg.model_path;
            session.context.reset();
            return;
        }

        session.embedding_dimension = llama_model_n_embd_out(session.model->raw());
        if (session.config.embedding.dimensions > 0 &&
            session.config.embedding.dimensions != session.embedding_dimension) {
            session.load_error = "embedding.dimensions=" +
                std::to_string(session.config.embedding.dimensions) +
                " does not match model output dimension " +
                std::to_string(session.embedding_dimension) +
                "; dimension reduction is not performed implicitly";
            session.context.reset();
            session.model.reset();
            session.load_status = OperationStatus::ErrorInvalidConfig;
            return;
        }

        session.identity.model_id = session.model->metadata("general.name");
        if (session.identity.model_id.empty()) {
            std::error_code canonical_error;
            const auto canonical_path = std::filesystem::weakly_canonical(
                session.model->path(), canonical_error);
            session.identity.model_id = canonical_error ? session.model->path() : canonical_path.string();
        }

        const std::string declared_model_version = session.model->metadata("general.version");
        std::error_code size_error;
        const auto model_file_size = std::filesystem::file_size(session.model->path(), size_error);
        session.identity.model_version =
            (declared_model_version.empty() ? "gguf-version=unknown" :
                "gguf-version=" + declared_model_version) +
            ";file-size=" +
            (size_error ? std::string("unknown") : std::to_string(model_file_size)) +
            ";mtime=" + std::to_string(utils::file_mtime(session.model->path()));
        session.identity.dimension = session.embedding_dimension;
        session.identity.pooling = embedding_pooling_from_llama(
            llama_pooling_type(session.context->raw_ctx()));
        session.identity.normalize = session.config.embedding.normalize;
        session.identity.preprocessing_version =
            embedding_preprocessing_fingerprint(EmbeddingRequest{});
        session.load_status = OperationStatus::Success;
    } catch (const std::exception& e) {
        session.load_error = e.what();
        session.context.reset();
        session.model.reset();
    }
}

} // namespace simulacrum::engine
