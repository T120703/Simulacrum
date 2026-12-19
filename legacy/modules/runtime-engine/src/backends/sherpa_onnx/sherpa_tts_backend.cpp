// modules/runtime-engine/src/backends/sherpa_onnx/sherpa_tts_backend.cpp
#include "backends/sherpa_onnx/sherpa_tts_backend.hpp"
#include "utils/file_utils.hpp"

#include "sherpa-onnx/c-api/c-api.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <utility>

namespace simulacrum::engine {

namespace fs = std::filesystem;

namespace {

struct TtsUseGuard {
    std::shared_ptr<void> ref;
    std::atomic<int32_t>* counter = nullptr;
    std::chrono::steady_clock::time_point* last_used = nullptr;

    TtsUseGuard(std::shared_ptr<void> r, std::atomic<int32_t>* c,
                std::chrono::steady_clock::time_point* lu)
        : ref(std::move(r)), counter(c), last_used(lu) {
        if (counter) counter->fetch_add(1, std::memory_order_acq_rel);
    }
    ~TtsUseGuard() {
        if (last_used) *last_used = std::chrono::steady_clock::now();
        if (counter) counter->fetch_sub(1, std::memory_order_acq_rel);
    }
};

struct TtsCallbackContext {
    const TtsRequest*        request = nullptr;
    const std::atomic<bool>* runtime_abort = nullptr;
    int32_t                  sample_rate = 22050;
    bool                     stream = false;
    bool                     cancelled = false;
};

int32_t sherpa_tts_stream_callback(const float* samples, int32_t n, void* arg) {
    auto* ctx = static_cast<TtsCallbackContext*>(arg);
    if (!ctx) return 1;

    const bool aborted =
        (ctx->runtime_abort && ctx->runtime_abort->load(std::memory_order_relaxed)) ||
        (ctx->request && ctx->request->abort_signal &&
         ctx->request->abort_signal->load(std::memory_order_relaxed));
    if (aborted) {
        ctx->cancelled = true;
        return 0; // Hentikan sintesis kalimat berikutnya secara instan.
    }

    if (ctx->stream && ctx->request && ctx->request->on_audio_chunk && samples && n > 0) {
        ctx->request->on_audio_chunk(samples, static_cast<size_t>(n), ctx->sample_rate);
    }
    return 1;
}

bool same_tts_model_config(const TtsConfig& a, const TtsConfig& b) {
    return a.model.type == b.model.type &&
           a.model.model_path == b.model.model_path &&
           a.model.tokens_path == b.model.tokens_path &&
           a.model.lexicon_path == b.model.lexicon_path &&
           a.model.data_dir == b.model.data_dir &&
           a.model.voices_path == b.model.voices_path &&
           a.model.vocoder_path == b.model.vocoder_path &&
           a.model.n_threads == b.model.n_threads &&
           a.model.provider == b.model.provider &&
           a.synthesis.noise_scale == b.synthesis.noise_scale &&
           a.synthesis.noise_scale_w == b.synthesis.noise_scale_w &&
           a.synthesis.length_scale == b.synthesis.length_scale;
}

} // namespace

SherpaTtsBackend::TtsSession::~TtsSession() {
    if (tts) {
        SherpaOnnxDestroyOfflineTts(tts);
        tts = nullptr;
    }
}

void SherpaTtsBackend::load_tts(const TtsConfig& cfg, TtsSession& session) {
    if (session.tts) {
        SherpaOnnxDestroyOfflineTts(session.tts);
        session.tts = nullptr;
    }
    session.load_status = OperationStatus::ErrorModelLoadFailed;
    session.load_error.clear();
    session.config    = cfg;
    session.model_key = utils::canonical_model_key(cfg.model.model_path);

    std::error_code ec;
    if (cfg.model.model_path.empty() || !fs::is_regular_file(cfg.model.model_path, ec)) {
        session.load_status = OperationStatus::ErrorModelNotFound;
        session.load_error  = "File model ONNX TTS tidak ditemukan: " + cfg.model.model_path;
        return;
    }
    if (cfg.model.tokens_path.empty() || !fs::is_regular_file(cfg.model.tokens_path, ec)) {
        session.load_status = OperationStatus::ErrorModelNotFound;
        session.load_error  = "File tokens.txt TTS tidak ditemukan: " + cfg.model.tokens_path;
        return;
    }

    SherpaOnnxOfflineTtsConfig tcfg;
    std::memset(&tcfg, 0, sizeof(tcfg));

    tcfg.model.num_threads = std::max(1, cfg.model.n_threads);
    tcfg.model.provider    = cfg.model.provider.empty() ? "cpu" : cfg.model.provider.c_str();
    tcfg.model.debug       = 0;
    tcfg.max_num_sentences = 1; // 1 kalimat per chunk -> latensi streaming terendah

    if (cfg.model.type == "vits") {
        tcfg.model.vits.model         = cfg.model.model_path.c_str();
        tcfg.model.vits.tokens        = cfg.model.tokens_path.c_str();
        tcfg.model.vits.lexicon       = cfg.model.lexicon_path.c_str();
        tcfg.model.vits.data_dir      = cfg.model.data_dir.c_str();
        tcfg.model.vits.noise_scale   = cfg.synthesis.noise_scale;
        tcfg.model.vits.noise_scale_w = cfg.synthesis.noise_scale_w;
        tcfg.model.vits.length_scale  = cfg.synthesis.length_scale;
    } else if (cfg.model.type == "kokoro") {
        if (cfg.model.voices_path.empty() || !fs::is_regular_file(cfg.model.voices_path, ec)) {
            session.load_status = OperationStatus::ErrorModelNotFound;
            session.load_error  = "File voices.bin Kokoro tidak ditemukan: " + cfg.model.voices_path;
            return;
        }
        tcfg.model.kokoro.model        = cfg.model.model_path.c_str();
        tcfg.model.kokoro.voices       = cfg.model.voices_path.c_str();
        tcfg.model.kokoro.tokens       = cfg.model.tokens_path.c_str();
        tcfg.model.kokoro.data_dir     = cfg.model.data_dir.c_str();
        tcfg.model.kokoro.lexicon      = cfg.model.lexicon_path.c_str();
        tcfg.model.kokoro.length_scale = cfg.synthesis.length_scale;
    } else if (cfg.model.type == "matcha") {
        if (cfg.model.vocoder_path.empty() || !fs::is_regular_file(cfg.model.vocoder_path, ec)) {
            session.load_status = OperationStatus::ErrorModelNotFound;
            session.load_error  = "File vocoder Matcha tidak ditemukan: " + cfg.model.vocoder_path;
            return;
        }
        tcfg.model.matcha.acoustic_model = cfg.model.model_path.c_str();
        tcfg.model.matcha.vocoder        = cfg.model.vocoder_path.c_str();
        tcfg.model.matcha.tokens         = cfg.model.tokens_path.c_str();
        tcfg.model.matcha.lexicon        = cfg.model.lexicon_path.c_str();
        tcfg.model.matcha.data_dir       = cfg.model.data_dir.c_str();
        tcfg.model.matcha.noise_scale    = cfg.synthesis.noise_scale;
        tcfg.model.matcha.length_scale   = cfg.synthesis.length_scale;
    } else {
        session.load_status = OperationStatus::ErrorInvalidConfig;
        session.load_error  = "Tipe model TTS sherpa-onnx tidak dikenal: " + cfg.model.type;
        return;
    }

    session.tts = SherpaOnnxCreateOfflineTts(&tcfg);
    if (!session.tts) {
        session.load_status = OperationStatus::ErrorModelLoadFailed;
        session.load_error  = "SherpaOnnxCreateOfflineTts gagal memuat model: " + cfg.model.model_path;
        return;
    }

    session.sample_rate = SherpaOnnxOfflineTtsSampleRate(session.tts);
    session.load_status = OperationStatus::Success;
}

std::shared_ptr<SherpaTtsBackend::TtsSession> SherpaTtsBackend::get_or_create_from_file(
    const std::string& config_path) {

    std::shared_ptr<TtsSession> sess;
    {
        std::lock_guard<std::mutex> lock(registry_mutex_);
        auto it = sessions_.find(config_path);
        if (it != sessions_.end()) {
            sess = it->second;
        } else {
            sess = std::make_shared<TtsSession>();
            sess->session_key = config_path;
            sess->config_path = config_path;
            sessions_[config_path] = sess;
        }
    }

    std::lock_guard<std::mutex> slock(sess->mutex);
    const uint64_t fp = utils::file_fingerprint(config_path);
    if (!sess->valid() || fp != sess->config_fingerprint) {
        try {
            TtsConfig cfg = load_tts_config(config_path);
            sess->config_fingerprint = fp;
            if (!sess->valid() || !same_tts_model_config(sess->config, cfg)) {
                load_tts(cfg, *sess);
            } else {
                sess->config = std::move(cfg);
            }
        } catch (const std::exception& e) {
            sess->load_status = OperationStatus::ErrorInvalidConfig;
            sess->load_error  = e.what();
        }
    }
    sess->last_used = std::chrono::steady_clock::now();
    return sess;
}

std::shared_ptr<SherpaTtsBackend::TtsSession> SherpaTtsBackend::get_or_create_from_struct(
    const TtsConfig& config) {

    const std::string key = "struct::" + utils::canonical_model_key(config.model.model_path) +
                            "::" + config.model.type;
    std::shared_ptr<TtsSession> sess;
    {
        std::lock_guard<std::mutex> lock(registry_mutex_);
        auto it = sessions_.find(key);
        if (it != sessions_.end()) {
            sess = it->second;
        } else {
            sess = std::make_shared<TtsSession>();
            sess->session_key = key;
            sessions_[key] = sess;
        }
    }

    std::lock_guard<std::mutex> slock(sess->mutex);
    if (!sess->valid() || !same_tts_model_config(sess->config, config)) {
        load_tts(config, *sess);
    } else {
        sess->config = config;
    }
    sess->last_used = std::chrono::steady_clock::now();
    return sess;
}

Result<TtsResult> SherpaTtsBackend::run_synthesize(
    TtsSession& session,
    const TtsRequest& request,
    bool stream,
    const std::atomic<bool>* runtime_abort) {

    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();

    if (!session.valid()) {
        return Result<TtsResult>::error(session.load_status, session.load_error);
    }
    if ((runtime_abort && runtime_abort->load(std::memory_order_relaxed)) ||
        (request.abort_signal && request.abort_signal->load(std::memory_order_relaxed))) {
        TtsResult r;
        r.cancelled = true;
        r.success = true;
        return Result<TtsResult>::success(std::move(r));
    }

    const int32_t sid   = request.speaker_id.value_or(session.config.synthesis.default_speaker_id);
    const float   speed = request.speed.value_or(session.config.synthesis.default_speed);
    if (speed <= 0.0f) {
        return Result<TtsResult>::error(OperationStatus::ErrorInvalidInput,
                                        "TtsRequest::speed harus > 0");
    }

    TtsCallbackContext cb_ctx;
    cb_ctx.request       = &request;
    cb_ctx.runtime_abort = runtime_abort;
    cb_ctx.sample_rate   = session.sample_rate;
    cb_ctx.stream        = stream;

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif
    std::unique_ptr<const SherpaOnnxGeneratedAudio,
                    decltype(&SherpaOnnxDestroyOfflineTtsGeneratedAudio)>
        audio(SherpaOnnxOfflineTtsGenerateWithCallbackWithArg(
                  session.tts, request.text.c_str(), sid, speed,
                  sherpa_tts_stream_callback, &cb_ctx),
              SherpaOnnxDestroyOfflineTtsGeneratedAudio);
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

    TtsResult out;
    out.cancelled = cb_ctx.cancelled;
    if (audio && audio->samples && audio->n > 0) {
        out.audio.sample_rate = audio->sample_rate > 0 ? audio->sample_rate : session.sample_rate;
        out.audio.samples.assign(audio->samples, audio->samples + audio->n);
    } else if (!out.cancelled) {
        return Result<TtsResult>::error(OperationStatus::ErrorInternal,
                                        "SherpaOnnxOfflineTts menghasilkan 0 sample audio");
    }

    out.elapsed_ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    const double dur = out.audio.duration_sec();
    out.rtf     = dur > 0.0 ? ((out.elapsed_ms / 1000.0) / dur) : 0.0;
    out.success = true;
    return Result<TtsResult>::success(std::move(out));
}

Result<TtsResult> SherpaTtsBackend::synthesize(
    const std::string& config_path,
    const TtsRequest& request,
    const EngineConfig&,
    bool stream,
    const std::atomic<bool>* runtime_abort) {

    auto sess = get_or_create_from_file(config_path);
    TtsUseGuard use(sess, &sess->active_users, &sess->last_used);
    std::lock_guard<std::mutex> slock(sess->mutex);
    return run_synthesize(*sess, request, stream, runtime_abort);
}

Result<TtsResult> SherpaTtsBackend::synthesize(
    const TtsConfig& config,
    const TtsRequest& request,
    const EngineConfig&,
    bool stream,
    const std::atomic<bool>* runtime_abort) {

    auto sess = get_or_create_from_struct(config);
    TtsUseGuard use(sess, &sess->active_users, &sess->last_used);
    std::lock_guard<std::mutex> slock(sess->mutex);
    return run_synthesize(*sess, request, stream, runtime_abort);
}

void SherpaTtsBackend::preload(const std::string& config_path, const EngineConfig&) {
    (void)get_or_create_from_file(config_path);
}

std::vector<ResidentModelInfo> SherpaTtsBackend::resident_models() const {
    std::vector<ResidentModelInfo> out;
    std::lock_guard<std::mutex> lock(registry_mutex_);
    for (const auto& kv : sessions_) {
        const auto& s = kv.second;
        if (!s || !s->valid()) continue;
        ResidentModelInfo info;
        info.model_key = s->model_key;
        info.modality  = ModelModality::Tts;
        info.in_use    = s->is_in_use() || s.use_count() > 1;
        info.last_used = s->last_used;
        out.push_back(std::move(info));
    }
    return out;
}

void SherpaTtsBackend::evict_idle_model(const std::string& model_key) {
    std::vector<std::shared_ptr<TtsSession>> evicted;
    {
        std::lock_guard<std::mutex> lock(registry_mutex_);
        for (auto it = sessions_.begin(); it != sessions_.end();) {
            auto& s = it->second;
            if (s && s->model_key == model_key && !s->is_in_use() && s.use_count() <= 1) {
                evicted.push_back(std::move(s));
                it = sessions_.erase(it);
                continue;
            }
            ++it;
        }
    }
    evicted.clear();
}

void SherpaTtsBackend::shutdown() {
    std::unordered_map<std::string, std::shared_ptr<TtsSession>> copy;
    {
        std::lock_guard<std::mutex> lock(registry_mutex_);
        copy = std::move(sessions_);
    }
    copy.clear();
}

} // namespace simulacrum::engine
