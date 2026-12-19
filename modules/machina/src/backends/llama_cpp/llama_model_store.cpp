#include "backends/llama_cpp/llama_model_store.hpp"
#include "backends/llama_cpp/llama_backend_lifecycle.hpp"
#include "primitive/file_utils.hpp"

#include <exception>
#include <filesystem>
#include <future>
#include <mutex>
#include <sstream>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace simulacrum::machina {
namespace {
std::mutex g_store_mutex;
std::unordered_map<std::string, std::weak_ptr<LlamaModel>> g_pool;
std::unordered_map<std::string, std::shared_future<Result<std::shared_ptr<LlamaModel>>>> g_inflight;

enum llama_split_mode parse_split_mode(const std::string& mode) {
    if (mode == "layer") return LLAMA_SPLIT_MODE_LAYER;
    if (mode == "row") return LLAMA_SPLIT_MODE_ROW;
    if (mode == "tensor") return LLAMA_SPLIT_MODE_TENSOR;
    return LLAMA_SPLIT_MODE_NONE;
}
} // namespace

LlamaModel::LlamaModel(llama_model* model, std::string path)
    : model_(model), path_(std::move(path)) {}
LlamaModel::~LlamaModel() { if (model_) llama_model_free(model_); }

Result<std::shared_ptr<LlamaModel>> LlamaModel::load_from_file(const LlamaModelLoadOptions& opts) {
    std::error_code ec;
    if (opts.model_path.empty() || !std::filesystem::is_regular_file(opts.model_path, ec) || ec)
        return Result<std::shared_ptr<LlamaModel>>::error(OperationStatus::ErrorModelNotFound,
            "Model file not found or not a regular file: " + opts.model_path);
    if (!LlamaBackendLifecycle::is_initialized())
        return Result<std::shared_ptr<LlamaModel>>::error(OperationStatus::ErrorNotReady,
            "llama_cpp backend is not initialized");
    llama_model_params params = llama_model_default_params();
    params.n_gpu_layers = opts.n_gpu_layers;
    params.main_gpu = opts.main_gpu;
    params.split_mode = parse_split_mode(opts.split_mode);
    params.load_mode = llama_load_mode_from_str(opts.load_mode.c_str());
    if (opts.lazy_mode == "off") params.lazy_mode = LLAMA_LAZY_MODE_OFF;
    else if (opts.lazy_mode == "auto") params.lazy_mode = LLAMA_LAZY_MODE_AUTO;
    else if (opts.lazy_mode == "on") params.lazy_mode = LLAMA_LAZY_MODE_ON;
    else return Result<std::shared_ptr<LlamaModel>>::error(OperationStatus::ErrorInvalidConfig,
            "Unknown lazy_mode: " + opts.lazy_mode);
    params.check_tensors = opts.check_tensors;
    params.vocab_only = opts.vocab_only;
    params.use_extra_bufts = opts.use_extra_bufts;
    params.no_host = opts.no_host;
    params.no_alloc = opts.no_alloc;
    params.load_mtp = opts.load_mtp;
    llama_model* model = llama_model_load_from_file(opts.model_path.c_str(), params);
    if (!model) return Result<std::shared_ptr<LlamaModel>>::error(OperationStatus::ErrorModelLoadFailed,
            "llama.cpp failed to load model: " + opts.model_path);
    return Result<std::shared_ptr<LlamaModel>>::success(
        std::shared_ptr<LlamaModel>(new LlamaModel(model, opts.model_path)));
}

std::string LlamaModel::metadata(const std::string& key) const {
    if (!model_) return {};
    std::string value(1024, '\0');
    const int32_t size = llama_model_meta_val_str(model_, key.c_str(), value.data(), value.size());
    if (size < 0) return {};
    if (static_cast<size_t>(size) >= value.size()) {
        value.resize(static_cast<size_t>(size) + 1);
        const int32_t actual = llama_model_meta_val_str(model_, key.c_str(), value.data(), value.size());
        if (actual < 0) return {};
        value.resize(static_cast<size_t>(actual));
    } else value.resize(static_cast<size_t>(size));
    return value;
}
int32_t LlamaModel::n_vocab() const {
    const llama_vocab* vocab = model_ ? llama_model_get_vocab(model_) : nullptr;
    return vocab ? llama_vocab_n_tokens(vocab) : 0;
}
int32_t LlamaModel::n_ctx_train() const { return model_ ? llama_model_n_ctx_train(model_) : 0; }
int32_t LlamaModel::n_embd_out() const { return model_ ? llama_model_n_embd_out(model_) : 0; }
std::string LlamaModel::chat_template() const {
    const char* value = model_ ? llama_model_chat_template(model_, nullptr) : nullptr;
    return value ? value : "";
}

std::string LlamaModelStore::make_pool_key(const LlamaModelLoadOptions& opts) {
    std::ostringstream key;
    key << utils::canonical_model_key(opts.model_path) << '\n' << opts.n_gpu_layers << '\n'
        << opts.main_gpu << '\n' << opts.split_mode << '\n' << opts.load_mode << '\n'
        << opts.lazy_mode << '\n' << opts.check_tensors << opts.vocab_only << opts.use_extra_bufts
        << opts.no_host << opts.no_alloc << opts.load_mtp;
    return key.str();
}
Result<std::shared_ptr<LlamaModel>> LlamaModelStore::acquire(const LlamaModelLoadOptions& opts) {
    std::error_code ec;
    if (opts.model_path.empty() || !std::filesystem::is_regular_file(opts.model_path, ec) || ec)
        return Result<std::shared_ptr<LlamaModel>>::error(OperationStatus::ErrorModelNotFound,
            "Model file not found or not a regular file: " + opts.model_path);
    const std::string key = make_pool_key(opts);
    std::shared_future<Result<std::shared_ptr<LlamaModel>>> pending;
    std::promise<Result<std::shared_ptr<LlamaModel>>> promise;
    bool loader = false;
    {
        std::lock_guard<std::mutex> lock(g_store_mutex);
        if (auto it = g_pool.find(key); it != g_pool.end())
            if (auto model = it->second.lock()) return Result<std::shared_ptr<LlamaModel>>::success(std::move(model));
        if (auto it = g_inflight.find(key); it != g_inflight.end()) pending = it->second;
        else { loader = true; pending = promise.get_future().share(); g_inflight.emplace(key, pending); }
    }
    if (!loader) return pending.get();
    Result<std::shared_ptr<LlamaModel>> loaded;
    try { loaded = LlamaModel::load_from_file(opts); }
    catch (const std::exception& e) { loaded = Result<std::shared_ptr<LlamaModel>>::error(OperationStatus::ErrorModelLoadFailed, e.what()); }
    catch (...) { loaded = Result<std::shared_ptr<LlamaModel>>::error(OperationStatus::ErrorModelLoadFailed, "Unknown exception loading llama.cpp model"); }
    {
        std::lock_guard<std::mutex> lock(g_store_mutex);
        if (loaded.ok() && loaded.value) g_pool[key] = loaded.value;
        g_inflight.erase(key);
    }
    promise.set_value(loaded);
    return loaded;
}
void LlamaModelStore::release_unused() {
    std::lock_guard<std::mutex> lock(g_store_mutex);
    for (auto it = g_pool.begin(); it != g_pool.end();) {
        if (it->second.expired()) it = g_pool.erase(it); else ++it;
    }
}
size_t LlamaModelStore::loaded_model_count() {
    std::lock_guard<std::mutex> lock(g_store_mutex);
    std::unordered_set<std::string> unique;
    for (auto it = g_pool.begin(); it != g_pool.end();) {
        if (auto model = it->second.lock()) { unique.insert(utils::canonical_model_key(model->path())); ++it; }
        else it = g_pool.erase(it);
    }
    return unique.size();
}
std::vector<std::string> LlamaModelStore::loaded_model_paths() {
    std::lock_guard<std::mutex> lock(g_store_mutex);
    std::vector<std::string> paths;
    std::unordered_set<std::string> seen;
    for (auto it = g_pool.begin(); it != g_pool.end();) {
        if (auto model = it->second.lock()) {
            const std::string path = utils::canonical_model_key(model->path());
            if (seen.insert(path).second) paths.push_back(path);
            ++it;
        } else it = g_pool.erase(it);
    }
    return paths;
}
} // namespace simulacrum::machina
