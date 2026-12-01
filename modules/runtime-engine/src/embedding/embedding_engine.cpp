#include "embedding/embedding_engine.hpp"
#include "model/tokenizer.hpp"

#include "llama.h"

#include <cmath>
#include <algorithm>
#include <sstream>
#include <filesystem>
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
        case LLAMA_POOLING_TYPE_CLS: return EmbeddingPooling::Cls;
        case LLAMA_POOLING_TYPE_LAST: return EmbeddingPooling::Last;
        case LLAMA_POOLING_TYPE_RANK: return EmbeddingPooling::Rank;
        default: return EmbeddingPooling::Unspecified;
    }
}

} // anonymous namespace

Result<EmbeddingResult> EmbeddingEngine::embed(const std::string& config_path,
                                              const EmbeddingRequest& request,
                                              const EngineConfig& engine_cfg) {
    if (!request.valid()) {
        return Result<EmbeddingResult>::error(OperationStatus::ErrorInvalidConfig, "Text tidak boleh kosong");
    }

    try {
        auto session = get_or_create_session(config_path, engine_cfg);
        struct EmbeddingUseGuard {
            std::shared_ptr<EmbeddingSession> s;
            explicit EmbeddingUseGuard(std::shared_ptr<EmbeddingSession> sess) : s(std::move(sess)) {
                if (s) s->active_users.fetch_add(1, std::memory_order_acq_rel);
            }
            ~EmbeddingUseGuard() {
                if (s) s->active_users.fetch_sub(1, std::memory_order_acq_rel);
            }
        } use_guard(session);

        // Kunci eksklusif HANYA untuk sesi embedding ini saat decode
        std::lock_guard<std::mutex> lock(session->mutex);

        if (!session->valid()) {
            return Result<EmbeddingResult>::error(session->load_status, session->load_error);
        }
        session->last_used = std::chrono::steady_clock::now();

        std::string text = request.render();
        auto tokens = Tokenizer(session->model).tokenize(text, true, true);
        if (tokens.empty()) {
            return Result<EmbeddingResult>::error(OperationStatus::ErrorInternal, "Tokenisasi embedding 0 token");
        }
        if (tokens.size() > session->config.model.n_ctx) {
            return Result<EmbeddingResult>::error(OperationStatus::ErrorTokenLimit,
                "Embedding input has " + std::to_string(tokens.size()) +
                " tokens, exceeding model.n_ctx=" +
                std::to_string(session->config.model.n_ctx) +
                "; input was not truncated");
        }
        if (tokens.size() > session->config.model.n_batch) {
            return Result<EmbeddingResult>::error(OperationStatus::ErrorTokenLimit,
                "Embedding input has " + std::to_string(tokens.size()) +
                " tokens, exceeding model.n_batch=" +
                std::to_string(session->config.model.n_batch) +
                "; encoder pooling requires the complete sequence in one decode, input was not truncated");
        }

        const int32_t decode_status = session->context->decode_embedding(tokens);
        if (decode_status != 0) {
            if (decode_status == 1) {
                return Result<EmbeddingResult>::error(OperationStatus::ErrorTokenLimit,
                    "Embedding batch does not fit the context KV cache; reduce input tokens or increase model.n_ctx");
            }
            return Result<EmbeddingResult>::error(OperationStatus::ErrorInternal,
                "llama_decode failed for embedding input (status " + std::to_string(decode_status) + ")");
        }

        llama_context* raw_ctx = session->context->raw_ctx();
        const float* embd = llama_get_embeddings_seq(raw_ctx, 0);
        if (!embd) {
            return Result<EmbeddingResult>::error(OperationStatus::ErrorEmbeddingNotSupported,
                "Model/context tidak menghasilkan embedding sequence; pastikan model mendukung pooling untuk embedding");
        }

        const int n_embd = session->embedding_dimension;
        if (n_embd <= 0) {
            return Result<EmbeddingResult>::error(OperationStatus::ErrorEmbeddingNotSupported,
                "Model melaporkan dimensi embedding yang tidak valid");
        }

        EmbeddingResult result;
        result.values.assign(embd, embd + n_embd);
        result.dimension = n_embd;
        result.identity = session->identity;
        result.identity.preprocessing_version = embedding_preprocessing_fingerprint(request);

        if (session->config.embedding.normalize) {
            float norm = 0.0f;
            for (float v : result.values) norm += v * v;
            norm = std::sqrt(norm);
            if (norm > 1e-10f) {
                for (float& v : result.values) v /= norm;
            }
        }

        return Result<EmbeddingResult>::success(std::move(result));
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

    BatchEmbeddingResult batch_result;
    batch_result.items.reserve(request.requests.size());
    for (size_t i = 0; i < request.requests.size(); ++i) {
        auto result = embed(config_path, request.requests[i], engine_cfg);
        BatchEmbeddingResult::Item item;
        item.input_index = i;
        item.status = result.status;
        item.embedding = std::move(result.value);
        item.error_message = std::move(result.error_message);
        batch_result.items.push_back(std::move(item));
    }
    return Result<BatchEmbeddingResult>::success(std::move(batch_result));
}

void EmbeddingEngine::preload(const std::string& config_path, const EngineConfig& engine_cfg) {
    get_or_create_session(config_path, engine_cfg);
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
        info.modality = ModelModality::Embedding;
        info.in_use = sess->is_in_use() || sess.use_count() > 1;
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
        if (kv.second) {
            std::lock_guard<std::mutex> lock(kv.second->mutex);
            kv.second->context.reset();
            kv.second->model.reset();
        }
    }
}

std::shared_ptr<EmbeddingSession> EmbeddingEngine::get_or_create_session(const std::string& config_path,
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
    session.load_status = OperationStatus::ErrorInvalidConfig;
    session.load_error.clear();
    try {
        session.config = load_embedding_config(config_path);
        session.config_path = config_path;
        session.config_mtime = utils::file_mtime(config_path);
        session.config_fingerprint = utils::file_fingerprint(config_path);

        ModelConfig mcfg;
        mcfg.model_path   = session.config.model.path;
        mcfg.n_gpu_layers = 0;
        mcfg.load_mode    = engine_cfg.load_mode;
        mcfg.lazy_mode    = engine_cfg.lazy_mode;

        std::error_code path_error;
        if (!std::filesystem::is_regular_file(mcfg.model_path, path_error)) {
            session.load_status = OperationStatus::ErrorModelNotFound;
            session.load_error = "Model file is missing or is not a regular file: " + mcfg.model_path;
            return;
        }

        session.model = ModelManager::acquire(mcfg);
        if (!session.model) {
            session.load_status = OperationStatus::ErrorModelLoadFailed;
            session.load_error = "llama.cpp failed to load model: " + mcfg.model_path;
            return;
        }

        int32_t resolved_threads = 4;
        if (session.config.model.n_threads == "auto" || session.config.model.n_threads.empty()) {
            const unsigned int hw = std::thread::hardware_concurrency();
            resolved_threads = hw > 0 ? static_cast<int32_t>(hw) : 4;
        } else {
            resolved_threads = std::max(1, std::stoi(session.config.model.n_threads));
        }

        ContextConfig ccfg;
        ccfg.n_ctx           = session.config.model.n_ctx;
        ccfg.n_batch         = session.config.model.n_batch;
        ccfg.n_ubatch        = session.config.model.n_batch;
        ccfg.n_threads       = resolved_threads;
        ccfg.n_threads_batch = resolved_threads;
        ccfg.embeddings      = true;
        ccfg.pooling = session.config.embedding.pooling == "auto" ?
            "unspecified" : session.config.embedding.pooling;

        session.context = std::make_unique<ExecutionContext>(session.model, ccfg, SamplerConfig{}, GenerationConfig{});
        if (!session.context->raw_ctx()) {
            session.load_status = OperationStatus::ErrorContextCreateFailed;
            session.load_error = "Failed to create embedding context for model: " + mcfg.model_path;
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
            session.identity.model_id = canonical_error ?
                session.model->path() : canonical_path.string();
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