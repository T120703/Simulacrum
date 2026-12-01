#include "generation/session_manager.hpp"

#include <cmath>
#include <filesystem>
#include <system_error>

namespace simulacrum::engine {

namespace {

ModelConfig to_agent_model(const LlmConfig::Model& m, const EngineConfig& runtime) {
    ModelConfig cfg;
    cfg.model_path      = m.path;
    cfg.n_gpu_layers    = 0;
    cfg.check_tensors   = m.check_tensors;
    cfg.vocab_only      = m.vocab_only;
    cfg.use_extra_bufts = m.use_extra_bufts;
    cfg.no_host         = m.no_host;
    cfg.no_alloc        = m.no_alloc;
    cfg.load_mtp        = m.load_mtp;
    cfg.load_mode       = runtime.load_mode;
    cfg.lazy_mode       = runtime.lazy_mode;
    return cfg;
}

ContextConfig to_agent_context(const LlmConfig::Context& c) {
    ContextConfig cfg;
    cfg.n_ctx           = c.n_ctx;
    cfg.n_batch         = c.n_batch;
    cfg.n_ubatch        = c.n_ubatch;
    cfg.n_threads       = c.n_threads;
    cfg.n_threads_batch = c.n_threads_batch;
    cfg.embeddings      = c.embeddings;
    cfg.offload_kqv     = c.offload_kqv;
    cfg.op_offload      = c.op_offload;
    cfg.swa_full        = c.swa_full;
    cfg.kv_unified      = c.kv_unified;
    cfg.no_perf         = c.no_perf;
    cfg.n_seq_max       = c.n_seq_max;
    cfg.n_rs_seq        = c.n_rs_seq;
    cfg.flash_attn      = c.flash_attn;
    cfg.pooling         = c.pooling;
    cfg.type_k          = c.type_k < 0 ? "" : std::to_string(c.type_k);
    cfg.type_v          = c.type_v < 0 ? "" : std::to_string(c.type_v);
    cfg.ctx_type        = c.ctx_type;
    cfg.rope_scaling_type = c.rope_scaling_type;
    cfg.attention_type  = c.attention_type;
    cfg.rope_freq_base  = c.rope_freq_base;
    cfg.rope_freq_scale = c.rope_freq_scale;
    cfg.yarn_ext_factor = c.yarn_ext_factor;
    cfg.yarn_attn_factor= c.yarn_attn_factor;
    cfg.yarn_beta_fast  = c.yarn_beta_fast;
    cfg.yarn_beta_slow  = c.yarn_beta_slow;
    cfg.yarn_orig_ctx   = c.yarn_orig_ctx;
    cfg.defrag_thold    = c.defrag_thold;
    cfg.moe_cache_size  = c.moe_cache_size;
    return cfg;
}

bool same_model_and_context(const LlmConfig& a, const LlmConfig& b) {
    const auto& am = a.model;
    const auto& bm = b.model;
    const auto& ac = a.context;
    const auto& bc = b.context;
    return am.path == bm.path && am.check_tensors == bm.check_tensors &&
        am.use_extra_bufts == bm.use_extra_bufts && am.vocab_only == bm.vocab_only &&
        am.no_host == bm.no_host && am.no_alloc == bm.no_alloc && am.load_mtp == bm.load_mtp &&
        ac.n_ctx == bc.n_ctx && ac.n_batch == bc.n_batch && ac.n_ubatch == bc.n_ubatch &&
        ac.n_threads == bc.n_threads && ac.n_threads_batch == bc.n_threads_batch &&
        ac.embeddings == bc.embeddings && ac.offload_kqv == bc.offload_kqv &&
        ac.op_offload == bc.op_offload && ac.swa_full == bc.swa_full &&
        ac.kv_unified == bc.kv_unified && ac.no_perf == bc.no_perf &&
        ac.flash_attn == bc.flash_attn &&
        ac.pooling == bc.pooling && ac.type_k == bc.type_k && ac.type_v == bc.type_v &&
        ac.ctx_type == bc.ctx_type && ac.rope_scaling_type == bc.rope_scaling_type &&
        ac.attention_type == bc.attention_type && ac.rope_freq_base == bc.rope_freq_base &&
        ac.rope_freq_scale == bc.rope_freq_scale && ac.yarn_ext_factor == bc.yarn_ext_factor &&
        ac.yarn_attn_factor == bc.yarn_attn_factor && ac.yarn_beta_fast == bc.yarn_beta_fast &&
        ac.yarn_beta_slow == bc.yarn_beta_slow && ac.yarn_orig_ctx == bc.yarn_orig_ctx &&
        ac.defrag_thold == bc.defrag_thold && ac.n_seq_max == bc.n_seq_max &&
        ac.n_rs_seq == bc.n_rs_seq && ac.moe_cache_size == bc.moe_cache_size;
}

std::string make_dynamic_session_key(const LlmConfig& cfg, const std::string& session_id) {
    return cfg.model.path + "::" + session_id;
}

} // anonymous namespace

std::shared_ptr<GenerationSession> GenerationSessionManager::get_or_create(
    const std::string& config_path,
    const std::string& session_id,
    const EngineConfig& engine_cfg) {

    std::shared_ptr<GenerationSession> session;
    const std::string key = utils::make_session_key(config_path, session_id);

    {
        std::lock_guard<std::mutex> lock(registry_mutex_);
        evict_expired_locked(engine_cfg);
        auto it = sessions_.find(key);
        bool is_new = (it == sessions_.end());
        if (!is_new) {
            session = it->second;
        } else {
            evict_lru_if_needed_locked(engine_cfg);
            session = std::make_shared<GenerationSession>();
            sessions_[key] = session;
        }
        record_access_locked(key, is_new, engine_cfg);
    }

    // Lakukan inisialisasi/reload dengan mengunci session mutex, bukan registry mutex
    std::lock_guard<std::mutex> s_lock(session->mutex);
    if (!session->valid()) {
        load_session(config_path, session_id, *session, engine_cfg);
    } else if (session->config_changed()) {
        try {
            auto updated = load_llm_config(config_path);
            if (same_model_and_context(session->config, updated)) {
                session->config = std::move(updated);
                session->config_mtime = utils::file_mtime(config_path);
                session->config_fingerprint = utils::file_fingerprint(config_path);
                session->load_status = OperationStatus::Success;
                session->load_error.clear();
            } else {
                load_session(config_path, session_id, *session, engine_cfg);
            }
        } catch (const std::exception& e) {
            session->load_status = OperationStatus::ErrorInvalidConfig;
            session->load_error = e.what();
        }
    }

    session->last_used = std::chrono::steady_clock::now();
    return session;
}

std::shared_ptr<GenerationSession> GenerationSessionManager::get_or_create(
    const LlmConfig& config,
    const std::string& session_id,
    const EngineConfig& engine_cfg) {

    std::shared_ptr<GenerationSession> session;
    const std::string key = make_dynamic_session_key(config, session_id);

    {
        std::lock_guard<std::mutex> lock(registry_mutex_);
        evict_expired_locked(engine_cfg);
        auto it = sessions_.find(key);
        bool is_new = (it == sessions_.end());
        if (!is_new) {
            session = it->second;
        } else {
            evict_lru_if_needed_locked(engine_cfg);
            session = std::make_shared<GenerationSession>();
            sessions_[key] = session;
        }
        record_access_locked(key, is_new, engine_cfg);
    }

    std::lock_guard<std::mutex> s_lock(session->mutex);
    if (!session->valid()) {
        load_session_from_struct(config, session_id, *session, engine_cfg);
    } else if (!same_model_and_context(session->config, config)) {
        // Parameter berat (model/context) berubah: recreate context & KV.
        load_session_from_struct(config, session_id, *session, engine_cfg);
    } else {
        // Parameter ringan (sampler, prompt, template): timpa config saja,
        // model dan KV-cache tetap utuh.
        session->config = config;
        session->session_id = session_id;
        session->load_status = OperationStatus::Success;
        session->load_error.clear();
    }

    session->last_used = std::chrono::steady_clock::now();
    return session;
}

void GenerationSessionManager::load_session(const std::string& config_path,
                                            const std::string& session_id,
                                            GenerationSession& session,
                                            const EngineConfig& engine_cfg) {
    session.context.reset();
    session.model.reset();
    session.kv_tokens.clear();
    session.load_status = OperationStatus::ErrorInvalidConfig;
    session.load_error.clear();

    try {
        session.config = load_llm_config(config_path);
        session.config_path = config_path;
        session.session_id = session_id;
        session.config_mtime = utils::file_mtime(config_path);
        session.config_fingerprint = utils::file_fingerprint(config_path);

        auto model_cfg = to_agent_model(session.config.model, engine_cfg);
        std::error_code path_error;
        if (!std::filesystem::is_regular_file(model_cfg.model_path, path_error)) {
            session.load_status = OperationStatus::ErrorModelNotFound;
            session.load_error = "Model file is missing or is not a regular file: " + model_cfg.model_path;
            return;
        }

        session.model = ModelManager::acquire(model_cfg);
        if (!session.model) {
            session.load_status = OperationStatus::ErrorModelLoadFailed;
            session.load_error = "llama.cpp failed to load model: " + model_cfg.model_path;
            return;
        }

        auto ctx_cfg = to_agent_context(session.config.context);
        session.context = std::make_unique<ExecutionContext>(session.model, ctx_cfg, SamplerConfig{}, GenerationConfig{});
        if (!session.context->raw_ctx()) {
            session.load_status = OperationStatus::ErrorContextCreateFailed;
            session.load_error = "Failed to create inference context for model: " + model_cfg.model_path;
            session.context.reset();
            return;
        }

        session.load_status = OperationStatus::Success;
    } catch (const std::exception& e) {
        session.load_error = e.what();
        session.context.reset();
        session.model.reset();
    }
}

void GenerationSessionManager::load_session_from_struct(
    const LlmConfig& config,
    const std::string& session_id,
    GenerationSession& session,
    const EngineConfig& engine_cfg) {

    session.context.reset();
    session.model.reset();
    session.kv_tokens.clear();
    session.load_status = OperationStatus::ErrorInvalidConfig;
    session.load_error.clear();

    session.config = config;
    session.session_id = session_id;
    session.config_path = config.model.path;
    session.config_mtime = -1;
    session.config_fingerprint = 0;

    try {
        if (config.model.path.empty()) {
            session.load_status = OperationStatus::ErrorInvalidConfig;
            session.load_error = "required config field 'model.path' is missing or empty";
            return;
        }
        if (config.thinking_mode != "auto" && config.thinking_mode != "enabled" &&
            config.thinking_mode != "disabled") {
            session.load_status = OperationStatus::ErrorInvalidConfig;
            session.load_error = "config field 'thinking_mode' must be 'auto', 'enabled', or 'disabled'";
            return;
        }
        if (config.reasoning_format != "none" && config.reasoning_format != "auto" &&
            config.reasoning_format != "deepseek" && config.reasoning_format != "deepseek-legacy") {
            session.load_status = OperationStatus::ErrorInvalidConfig;
            session.load_error = "config field 'reasoning_format' must be 'none', 'auto', 'deepseek', or 'deepseek-legacy'";
            return;
        }
        if (config.context.n_ctx == 0 || config.context.n_batch == 0 || config.context.n_seq_max == 0) {
            session.load_status = OperationStatus::ErrorInvalidConfig;
            session.load_error = "context.n_ctx, n_batch, and n_seq_max must be greater than zero";
            return;
        }
        const auto& sc = config.sampler;
        if ((sc.mode != "standard" && sc.mode != "greedy" && sc.mode != "mirostat_v2" && sc.mode != "dry") ||
            !std::isfinite(sc.temperature) || !std::isfinite(sc.top_p) || !std::isfinite(sc.min_p) ||
            !std::isfinite(sc.banned_token_bias) || sc.banned_token_bias >= 0.0f ||
            ((sc.mode == "standard" || sc.mode == "dry") &&
                (sc.top_k < 1 || sc.top_p <= 0.0f || sc.top_p > 1.0f || sc.min_p < 0.0f || sc.min_p > 1.0f)) ||
            (sc.mode == "standard" && sc.temperature <= 0.0f)) {
            session.load_status = OperationStatus::ErrorInvalidConfig;
            session.load_error = "one or more sampler parameters are outside their valid range";
            return;
        }
        auto model_cfg = to_agent_model(config.model, engine_cfg);
        std::error_code path_error;
        if (!std::filesystem::is_regular_file(model_cfg.model_path, path_error)) {
            session.load_status = OperationStatus::ErrorModelNotFound;
            session.load_error = "Model file is missing or is not a regular file: " + model_cfg.model_path;
            return;
        }

        session.model = ModelManager::acquire(model_cfg);
        if (!session.model) {
            session.load_status = OperationStatus::ErrorModelLoadFailed;
            session.load_error = "llama.cpp failed to load model: " + model_cfg.model_path;
            return;
        }

        auto ctx_cfg = to_agent_context(config.context);
        session.context = std::make_unique<ExecutionContext>(session.model, ctx_cfg, SamplerConfig{}, GenerationConfig{});
        if (!session.context->raw_ctx()) {
            session.load_status = OperationStatus::ErrorContextCreateFailed;
            session.load_error = "Failed to create inference context for model: " + model_cfg.model_path;
            session.context.reset();
            return;
        }

        session.load_status = OperationStatus::Success;
    } catch (const std::exception& e) {
        session.load_error = e.what();
        session.context.reset();
        session.model.reset();
    }
}

void GenerationSessionManager::touch_lru_locked(const std::string& key) {
    auto it = lru_map_.find(key);
    if (it != lru_map_.end()) lru_list_.erase(it->second);
    lru_list_.push_front(key);
    lru_map_[key] = lru_list_.begin();
}

void GenerationSessionManager::record_access_locked(const std::string& key,
                                                    bool is_new,
                                                    const EngineConfig& engine_cfg) {
    if (engine_cfg.session.eviction == SessionConfig::EvictionPolicy::FIFO && !is_new) {
        // FIFO hanya mencatat urutan saat pertama kali masuk, tidak dipindahkan saat diakses ulang
        return;
    }
    touch_lru_locked(key);
}

void GenerationSessionManager::evict_expired_locked(const EngineConfig& engine_cfg) {
    if (engine_cfg.session.idle_timeout_sec == 0) return;
    const auto now = std::chrono::steady_clock::now();
    const auto timeout = std::chrono::seconds(engine_cfg.session.idle_timeout_sec);

    for (auto it = sessions_.begin(); it != sessions_.end();) {
        auto& sess = it->second;
        if (sess && !sess->is_in_use() && sess.use_count() <= 1 &&
            (now - sess->last_used) >= timeout) {
            auto lru_it = lru_map_.find(it->first);
            if (lru_it != lru_map_.end()) {
                lru_list_.erase(lru_it->second);
                lru_map_.erase(lru_it);
            }
            it = sessions_.erase(it);
        } else {
            ++it;
        }
    }
}

void GenerationSessionManager::evict_lru_if_needed_locked(const EngineConfig& engine_cfg) {
    if (engine_cfg.session.eviction == SessionConfig::EvictionPolicy::None) {
        return;
    }
    size_t max_sessions = engine_cfg.session.max_active_sessions;
    if (max_sessions == 0) max_sessions = 3;

    while (sessions_.size() >= max_sessions) {
        // Cari kandidat korban dari urutan terbelakang (paling lama tidak dipakai)
        auto victim_it = lru_list_.end();
        for (auto it = lru_list_.end(); it != lru_list_.begin();) {
            --it;
            const std::string& key = *it;
            auto sit = sessions_.find(key);
            if (sit != sessions_.end()) {
                // Sesi AMAN dieviksi HANYA jika tidak ada thread lain yang sedang menggunakannya:
                // 1. active_users == 0 (tidak ada loop inferensi yang memegang sesi)
                // 2. use_count <= 1 (hanya map registry yang menyimpan referensi pointer)
                if (!sit->second->is_in_use() && sit->second.use_count() <= 1) {
                    victim_it = it;
                    break;
                }
            }
        }

        // Jika semua sesi di memori sedang aktif digunakan, hentikan eviksi
        if (victim_it == lru_list_.end()) {
            break;
        }

        std::string victim_key = *victim_it;
        lru_list_.erase(victim_it);
        lru_map_.erase(victim_key);
        sessions_.erase(victim_key);
    }
}

void GenerationSessionManager::reset_session(const std::string& config_path, const std::string& session_id) {
    std::shared_ptr<GenerationSession> session;
    const std::string key = utils::make_session_key(config_path, session_id);
    {
        std::lock_guard<std::mutex> lock(registry_mutex_);
        auto it = sessions_.find(key);
        if (it != sessions_.end()) session = it->second;
    }
    if (session) {
        std::lock_guard<std::mutex> lock(session->mutex);
        if (session->context) {
            session->context->clear_kv();
            session->kv_tokens.clear();
        }
    }
}

void GenerationSessionManager::reset_session(const std::string& session_id) {
    std::vector<std::shared_ptr<GenerationSession>> targets;
    {
        std::lock_guard<std::mutex> lock(registry_mutex_);
        for (auto& kv : sessions_) {
            if (kv.second && kv.second->session_id == session_id) {
                targets.push_back(kv.second);
            }
        }
    }
    for (auto& session : targets) {
        std::lock_guard<std::mutex> lock(session->mutex);
        if (session->context) {
            session->context->clear_kv();
            session->kv_tokens.clear();
        }
    }
}

void GenerationSessionManager::reset_all_sessions(const std::string& config_path) {
    std::vector<std::shared_ptr<GenerationSession>> targets;
    {
        std::lock_guard<std::mutex> lock(registry_mutex_);
        for (auto& kv : sessions_) {
            if (kv.second && kv.second->config_path == config_path) {
                targets.push_back(kv.second);
            }
        }
    }
    for (auto& session : targets) {
        std::lock_guard<std::mutex> lock(session->mutex);
        if (session->context) {
            session->context->clear_kv();
            session->kv_tokens.clear();
        }
    }
}

void GenerationSessionManager::evict_idle_models_except(
    const std::unordered_set<std::string>& keep_model_keys,
    size_t max_idle_other_models) {

    std::vector<std::shared_ptr<GenerationSession>> evicted_sessions;

    {
        std::lock_guard<std::mutex> lock(registry_mutex_);

        std::unordered_set<std::string> busy_models;
        for (const auto& kv : sessions_) {
            const auto& sess = kv.second;
            if (!sess || !sess->model) continue;
            const std::string mkey = utils::canonical_model_key(sess->model->path());
            if (sess->is_in_use() || sess.use_count() > 1) busy_models.insert(mkey);
        }

        // lru_list_: terbaru di depan, paling lama dipakai di ekor.
        std::vector<std::string> idle_other_models_mru;
        std::unordered_set<std::string> seen_models;
        for (const auto& skey : lru_list_) {
            auto sit = sessions_.find(skey);
            if (sit == sessions_.end() || !sit->second || !sit->second->model) continue;
            const std::string mkey = utils::canonical_model_key(sit->second->model->path());
            if (keep_model_keys.count(mkey) || busy_models.count(mkey)) continue;
            if (seen_models.insert(mkey).second) idle_other_models_mru.push_back(mkey);
        }

        if (idle_other_models_mru.size() <= max_idle_other_models) return;

        std::unordered_set<std::string> models_to_evict;
        for (size_t i = max_idle_other_models; i < idle_other_models_mru.size(); ++i) {
            models_to_evict.insert(idle_other_models_mru[i]);
        }

        for (auto it = sessions_.begin(); it != sessions_.end();) {
            auto& sess = it->second;
            if (sess && sess->model && !sess->is_in_use() && sess.use_count() <= 1) {
                const std::string mkey = utils::canonical_model_key(sess->model->path());
                if (models_to_evict.count(mkey)) {
                    auto lru_it = lru_map_.find(it->first);
                    if (lru_it != lru_map_.end()) {
                        lru_list_.erase(lru_it->second);
                        lru_map_.erase(lru_it);
                    }
                    evicted_sessions.push_back(std::move(sess));
                    it = sessions_.erase(it);
                    continue;
                }
            }
            ++it;
        }
    }

    // Lepaskan context/model di luar registry_mutex_ agar thread lain tidak menunggu.
    for (auto& sess : evicted_sessions) {
        std::lock_guard<std::mutex> s_lock(sess->mutex);
        sess->context.reset();
        sess->model.reset();
    }
}

std::vector<ResidentModelInfo> GenerationSessionManager::resident_models() const {
    std::lock_guard<std::mutex> lock(registry_mutex_);
    std::vector<ResidentModelInfo> out;
    out.reserve(sessions_.size());
    for (const auto& kv : sessions_) {
        const auto& sess = kv.second;
        if (!sess || !sess->model) continue;
        ResidentModelInfo info;
        info.model_key = utils::canonical_model_key(sess->model->path());
        info.modality = ModelModality::Llm;
        info.in_use = sess->is_in_use() || sess.use_count() > 1;
        info.last_used = sess->last_used;
        out.push_back(info);
    }
    return out;
}

void GenerationSessionManager::evict_idle_model(const std::string& model_key) {
    std::vector<std::shared_ptr<GenerationSession>> evicted;
    {
        std::lock_guard<std::mutex> lock(registry_mutex_);
        for (auto it = sessions_.begin(); it != sessions_.end();) {
            auto& sess = it->second;
            if (sess && sess->model && !sess->is_in_use() && sess.use_count() <= 1 &&
                utils::canonical_model_key(sess->model->path()) == model_key) {
                auto lru_it = lru_map_.find(it->first);
                if (lru_it != lru_map_.end()) {
                    lru_list_.erase(lru_it->second);
                    lru_map_.erase(lru_it);
                }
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

void GenerationSessionManager::shutdown() {
    std::unordered_map<std::string, std::shared_ptr<GenerationSession>> old_sessions;
    {
        std::lock_guard<std::mutex> lock(registry_mutex_);
        old_sessions = std::move(sessions_);
        lru_list_.clear();
        lru_map_.clear();
    }
    for (auto& kv : old_sessions) {
        if (kv.second) {
            std::lock_guard<std::mutex> lock(kv.second->mutex);
            kv.second->context.reset();
            kv.second->model.reset();
        }
    }
}

} // namespace simulacrum::engine
