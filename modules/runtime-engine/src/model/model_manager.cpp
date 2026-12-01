#include "model/model_manager.hpp"

#include "llama.h"

#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <string>
#include <filesystem>
#include <stdexcept>
#include <future>
#include <exception>

namespace simulacrum::engine {

namespace {
std::mutex g_pool_mutex;
std::unordered_map<std::string, std::weak_ptr<Model>> g_pool;
std::unordered_map<std::string, std::shared_future<std::shared_ptr<Model>>> g_inflight;
}

Model::Model(llama_model* m, std::string path) : model_(m), path_(std::move(path)) {}

Model::~Model() {
    if (model_) {
        llama_model_free(model_);
        model_ = nullptr;
    }
}

std::shared_ptr<Model> Model::load_from_file(const ModelConfig& cfg) {
    std::error_code path_error;
    if (cfg.model_path.empty() ||
        !std::filesystem::is_regular_file(cfg.model_path, path_error)) {
        return nullptr;
    }

    if (!BackendManager::is_initialized()) {
        BackendManager::initialize();
    }

    llama_model_params params = llama_model_default_params();
    params.n_gpu_layers = 0;
    if (cfg.load_mode != "auto" && cfg.load_mode != "none" &&
        cfg.load_mode != "mmap" && cfg.load_mode != "mlock" &&
        cfg.load_mode != "mmap+mlock" && cfg.load_mode != "dio") {
        throw std::runtime_error("unknown load mode: " + cfg.load_mode);
    }
    params.load_mode = llama_load_mode_from_str(cfg.load_mode.c_str());
    if (cfg.lazy_mode == "off") {
        params.lazy_mode = LLAMA_LAZY_MODE_OFF;
    } else if (cfg.lazy_mode == "auto") {
        params.lazy_mode = LLAMA_LAZY_MODE_AUTO;
    } else if (cfg.lazy_mode == "on") {
        params.lazy_mode = LLAMA_LAZY_MODE_ON;
    } else {
        throw std::runtime_error("unknown lazy mode: " + cfg.lazy_mode);
    }
    params.check_tensors = cfg.check_tensors;
    params.vocab_only = cfg.vocab_only;
    params.use_extra_bufts = cfg.use_extra_bufts;
    params.no_host = cfg.no_host;
    params.no_alloc = cfg.no_alloc;
    params.load_mtp = cfg.load_mtp;

    llama_model* m = llama_model_load_from_file(cfg.model_path.c_str(), params);
    if (!m) return nullptr;
    return std::shared_ptr<Model>(new Model(m, cfg.model_path));
}

std::string Model::metadata(const std::string& key) const {
    if (!model_) return {};
    char buf[256];
    int n = llama_model_meta_val_str(model_, key.c_str(), buf, sizeof(buf));
    if (n < 0) return {};
    return std::string(buf);
}

int32_t Model::n_vocab() const {
    if (!model_) return 0;
    const llama_vocab* v = llama_model_get_vocab(model_);
    return v ? llama_vocab_n_tokens(v) : 0;
}

int32_t Model::n_ctx_train() const {
    if (!model_) return 0;
    return llama_model_n_ctx_train(model_);
}

std::shared_ptr<Model> ModelManager::acquire(const ModelConfig& cfg) {
    std::error_code path_error;
    if (cfg.model_path.empty() || !std::filesystem::is_regular_file(cfg.model_path, path_error)) {
        return nullptr;
    }

    const std::string pool_key = cfg.model_path + "\n" + cfg.load_mode + "\n" + cfg.lazy_mode +
        "\n" + std::to_string(cfg.check_tensors) + std::to_string(cfg.vocab_only) +
        std::to_string(cfg.use_extra_bufts) + std::to_string(cfg.no_host) +
        std::to_string(cfg.no_alloc) + std::to_string(cfg.load_mtp);

    std::shared_future<std::shared_ptr<Model>> pending_future;
    std::promise<std::shared_ptr<Model>> load_promise;
    bool is_loader = false;

    // Langkah 1: Cek cache pool atau daftar in-flight loading
    {
        std::lock_guard<std::mutex> lock(g_pool_mutex);
        auto it = g_pool.find(pool_key);
        if (it != g_pool.end()) {
            if (auto sp = it->second.lock()) {
                return sp;
            }
        }

        auto inflight_it = g_inflight.find(pool_key);
        if (inflight_it != g_inflight.end()) {
            pending_future = inflight_it->second;
        } else {
            is_loader = true;
            pending_future = load_promise.get_future().share();
            g_inflight[pool_key] = pending_future;
        }
    }

    // Jika thread lain sedang memuat model ini, cukup tunggu hasilnya
    if (!is_loader) {
        return pending_future.get();
    }

    // Langkah 2: Muat file dari disk di luar lock
    std::shared_ptr<Model> loaded_model;
    std::exception_ptr load_exception;
    try {
        loaded_model = Model::load_from_file(cfg);
    } catch (...) {
        load_exception = std::current_exception();
    }

    // Langkah 3: Masukkan ke pool dan bersihkan status in-flight
    {
        std::lock_guard<std::mutex> lock(g_pool_mutex);
        if (loaded_model) {
            g_pool[pool_key] = loaded_model;
        }
        g_inflight.erase(pool_key);
    }

    if (load_exception) {
        load_promise.set_exception(load_exception);
        std::rethrow_exception(load_exception);
    }

    load_promise.set_value(loaded_model);
    return loaded_model;
}

void ModelManager::release_unused() {
    std::lock_guard<std::mutex> lock(g_pool_mutex);
    for (auto it = g_pool.begin(); it != g_pool.end();) {
        if (it->second.expired()) it = g_pool.erase(it);
        else ++it;
    }
}

size_t ModelManager::loaded_model_count() {
    std::lock_guard<std::mutex> lock(g_pool_mutex);
    std::unordered_set<std::string> unique;
    for (auto it = g_pool.begin(); it != g_pool.end();) {
        if (it->second.expired()) {
            it = g_pool.erase(it);
        } else {
            std::error_code ec;
            const auto p = it->second.lock()->path();
            auto canon = std::filesystem::weakly_canonical(std::filesystem::path(p), ec);
            unique.insert(ec ? p : canon.string());
            ++it;
        }
    }
    return unique.size();
}

std::vector<std::string> ModelManager::loaded_model_paths() {
    std::lock_guard<std::mutex> lock(g_pool_mutex);
    std::vector<std::string> out;
    std::unordered_set<std::string> seen;
    for (auto it = g_pool.begin(); it != g_pool.end();) {
        if (auto sp = it->second.lock()) {
            std::error_code ec;
            auto canon = std::filesystem::weakly_canonical(std::filesystem::path(sp->path()), ec);
            const std::string key = ec ? sp->path() : canon.string();
            if (seen.insert(key).second) out.push_back(key);
            ++it;
        } else {
            it = g_pool.erase(it);
        }
    }
    return out;
}

} // namespace simulacrum::engine
