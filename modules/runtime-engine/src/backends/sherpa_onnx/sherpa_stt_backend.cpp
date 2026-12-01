// modules/runtime-engine/src/backends/sherpa_onnx/sherpa_stt_backend.cpp
#include "backends/sherpa_onnx/sherpa_stt_backend.hpp"
#include "utils/file_utils.hpp"

#include "sherpa-onnx/c-api/c-api.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <utility>

namespace simulacrum::engine {

namespace fs = std::filesystem;

namespace {

struct SttUseGuard {
    std::shared_ptr<void> ref;
    std::atomic<int32_t>* counter = nullptr;
    std::chrono::steady_clock::time_point* last_used = nullptr;

    SttUseGuard(std::shared_ptr<void> r, std::atomic<int32_t>* c,
                std::chrono::steady_clock::time_point* lu)
        : ref(std::move(r)), counter(c), last_used(lu) {
        if (counter) counter->fetch_add(1, std::memory_order_acq_rel);
    }
    ~SttUseGuard() {
        if (last_used) *last_used = std::chrono::steady_clock::now();
        if (counter) counter->fetch_sub(1, std::memory_order_acq_rel);
    }
};

std::string find_file_in_dir(const std::string& dir,
                             const std::string& must_contain,
                             const std::string& ext) {
    if (dir.empty()) return {};
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return {};
    std::vector<std::string> matches;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        std::error_code file_ec;
        if (!entry.is_regular_file(file_ec)) continue;
        const std::string fname = entry.path().filename().string();
        if (!ext.empty() && entry.path().extension() != ext) continue;
        if (must_contain.empty() || fname.find(must_contain) != std::string::npos) {
            matches.push_back(entry.path().string());
        }
    }
    if (matches.empty()) return {};
    std::sort(matches.begin(), matches.end());
    return matches.front();
}

std::string trim_copy(const std::string& s) {
    size_t b = 0;
    while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    size_t e = s.size();
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

// Resampler linear mono ke 16 kHz (dipakai untuk Silero VAD).
std::vector<float> resample_linear_mono(const float* in, size_t n,
                                        int32_t src_rate, int32_t dst_rate) {
    if (!in || n == 0 || src_rate <= 0 || dst_rate <= 0) return {};
    if (src_rate == dst_rate) return std::vector<float>(in, in + n);

    const double ratio = static_cast<double>(dst_rate) / static_cast<double>(src_rate);
    const size_t out_n = std::max<size_t>(1, static_cast<size_t>(std::llround(n * ratio)));
    std::vector<float> out(out_n);

    for (size_t i = 0; i < out_n; ++i) {
        const double src_pos = static_cast<double>(i) / ratio;
        const size_t idx0 = std::min(static_cast<size_t>(src_pos), n - 1);
        const size_t idx1 = std::min(idx0 + 1, n - 1);
        const float frac  = static_cast<float>(src_pos - static_cast<double>(idx0));
        out[i] = in[idx0] * (1.0f - frac) + in[idx1] * frac;
    }
    return out;
}

std::string resolve_stt_model_key(const SttConfig& cfg) {
    const std::string raw = !cfg.model.model_dir.empty()
                                ? cfg.model.model_dir
                                : cfg.model.encoder_path;
    return utils::canonical_model_key(raw);
}

bool same_stt_model_config(const SttConfig& a, const SttConfig& b) {
    return a.model.type == b.model.type &&
           a.model.model_dir == b.model.model_dir &&
           a.model.encoder_path == b.model.encoder_path &&
           a.model.decoder_path == b.model.decoder_path &&
           a.model.joiner_path == b.model.joiner_path &&
           a.model.tokens_path == b.model.tokens_path &&
           a.model.language == b.model.language &&
           a.model.task == b.model.task &&
           a.model.n_threads == b.model.n_threads &&
           a.model.provider == b.model.provider &&
           a.decoding.method == b.decoding.method &&
           a.decoding.max_active_paths == b.decoding.max_active_paths;
}

} // namespace

SherpaSttBackend::SttSession::~SttSession() {
    if (recognizer) {
        SherpaOnnxDestroyOfflineRecognizer(recognizer);
        recognizer = nullptr;
    }
}

void SherpaSttBackend::load_recognizer(const SttConfig& cfg, SttSession& session) {
    if (session.recognizer) {
        SherpaOnnxDestroyOfflineRecognizer(session.recognizer);
        session.recognizer = nullptr;
    }
    session.load_status = OperationStatus::ErrorModelLoadFailed;
    session.load_error.clear();
    session.config    = cfg;
    session.model_key = resolve_stt_model_key(cfg);

    // Auto-discovery artefak dari model_dir bila path spesifik dikosongkan.
    std::string encoder = cfg.model.encoder_path;
    std::string decoder = cfg.model.decoder_path;
    std::string joiner  = cfg.model.joiner_path;
    std::string tokens  = cfg.model.tokens_path;

    if (tokens.empty()) tokens = find_file_in_dir(cfg.model.model_dir, "tokens", ".txt");

    if (cfg.model.type == "whisper") {
        if (encoder.empty()) encoder = find_file_in_dir(cfg.model.model_dir, "encoder", ".onnx");
        if (decoder.empty()) decoder = find_file_in_dir(cfg.model.model_dir, "decoder", ".onnx");
    } else if (cfg.model.type == "transducer") {
        if (encoder.empty()) encoder = find_file_in_dir(cfg.model.model_dir, "encoder", ".onnx");
        if (decoder.empty()) decoder = find_file_in_dir(cfg.model.model_dir, "decoder", ".onnx");
        if (joiner.empty())  joiner  = find_file_in_dir(cfg.model.model_dir, "joiner",  ".onnx");
    } else if (cfg.model.type == "paraformer" || cfg.model.type == "sense_voice") {
        if (encoder.empty()) encoder = find_file_in_dir(cfg.model.model_dir, "model", ".onnx");
    }

    std::error_code ec;
    if (tokens.empty() || !fs::is_regular_file(tokens, ec)) {
        session.load_status = OperationStatus::ErrorModelNotFound;
        session.load_error  = "File tokens.txt STT tidak ditemukan: " + tokens;
        return;
    }
    if (encoder.empty() || !fs::is_regular_file(encoder, ec)) {
        session.load_status = OperationStatus::ErrorModelNotFound;
        session.load_error  = "File model/encoder ONNX STT tidak ditemukan: " + encoder;
        return;
    }

    SherpaOnnxOfflineRecognizerConfig rcfg;
    std::memset(&rcfg, 0, sizeof(rcfg));

    rcfg.feat_config.sample_rate = 16000;
    rcfg.feat_config.feature_dim = 80;

    rcfg.model_config.tokens      = tokens.c_str();
    rcfg.model_config.num_threads = std::max(1, cfg.model.n_threads);
    rcfg.model_config.provider    = cfg.model.provider.empty() ? "cpu" : cfg.model.provider.c_str();
    rcfg.model_config.debug       = 0;

    const std::string lang = (cfg.model.language == "auto") ? "" : cfg.model.language;
    const std::string task = cfg.model.task.empty() ? "transcribe" : cfg.model.task;

    if (cfg.model.type == "whisper") {
        if (decoder.empty() || !fs::is_regular_file(decoder, ec)) {
            session.load_status = OperationStatus::ErrorModelNotFound;
            session.load_error  = "File decoder ONNX Whisper tidak ditemukan: " + decoder;
            return;
        }
        rcfg.model_config.whisper.encoder       = encoder.c_str();
        rcfg.model_config.whisper.decoder       = decoder.c_str();
        rcfg.model_config.whisper.language      = lang.c_str();
        rcfg.model_config.whisper.task          = task.c_str();
        rcfg.model_config.whisper.tail_paddings = -1;
    } else if (cfg.model.type == "transducer") {
        if (decoder.empty() || joiner.empty() ||
            !fs::is_regular_file(decoder, ec) || !fs::is_regular_file(joiner, ec)) {
            session.load_status = OperationStatus::ErrorModelNotFound;
            session.load_error  = "File decoder/joiner ONNX transducer tidak ditemukan";
            return;
        }
        rcfg.model_config.transducer.encoder = encoder.c_str();
        rcfg.model_config.transducer.decoder = decoder.c_str();
        rcfg.model_config.transducer.joiner  = joiner.c_str();
    } else if (cfg.model.type == "paraformer") {
        rcfg.model_config.paraformer.model = encoder.c_str();
    } else if (cfg.model.type == "sense_voice") {
        rcfg.model_config.sense_voice.model    = encoder.c_str();
        rcfg.model_config.sense_voice.language = lang.c_str();
        rcfg.model_config.sense_voice.use_itn  = 1;
    } else {
        session.load_status = OperationStatus::ErrorInvalidConfig;
        session.load_error  = "Tipe model STT sherpa-onnx tidak dikenal: " + cfg.model.type;
        return;
    }

    rcfg.decoding_method  = cfg.decoding.method.empty() ? "greedy_search" : cfg.decoding.method.c_str();
    rcfg.max_active_paths = std::max(1, cfg.decoding.max_active_paths);

    session.recognizer = SherpaOnnxCreateOfflineRecognizer(&rcfg);
    if (!session.recognizer) {
        session.load_status = OperationStatus::ErrorModelLoadFailed;
        session.load_error  = "SherpaOnnxCreateOfflineRecognizer gagal memuat model: " + session.model_key;
        return;
    }
    session.load_status = OperationStatus::Success;
}

std::shared_ptr<SherpaSttBackend::SttSession> SherpaSttBackend::get_or_create_from_file(
    const std::string& config_path) {

    std::shared_ptr<SttSession> sess;
    {
        std::lock_guard<std::mutex> lock(registry_mutex_);
        auto it = sessions_.find(config_path);
        if (it != sessions_.end()) {
            sess = it->second;
        } else {
            sess = std::make_shared<SttSession>();
            sess->session_key = config_path;
            sess->config_path = config_path;
            sessions_[config_path] = sess;
        }
    }

    std::lock_guard<std::mutex> slock(sess->mutex);
    const uint64_t fp = utils::file_fingerprint(config_path);
    if (!sess->valid() || fp != sess->config_fingerprint) {
        try {
            SttConfig cfg = load_stt_config(config_path);
            sess->config_fingerprint = fp;
            if (!sess->valid() || !same_stt_model_config(sess->config, cfg)) {
                load_recognizer(cfg, *sess);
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

std::shared_ptr<SherpaSttBackend::SttSession> SherpaSttBackend::get_or_create_from_struct(
    const SttConfig& config) {

    const std::string key = "struct::" + resolve_stt_model_key(config) + "::" + config.model.type;
    std::shared_ptr<SttSession> sess;
    {
        std::lock_guard<std::mutex> lock(registry_mutex_);
        auto it = sessions_.find(key);
        if (it != sessions_.end()) {
            sess = it->second;
        } else {
            sess = std::make_shared<SttSession>();
            sess->session_key = key;
            sessions_[key] = sess;
        }
    }

    std::lock_guard<std::mutex> slock(sess->mutex);
    if (!sess->valid() || !same_stt_model_config(sess->config, config)) {
        load_recognizer(config, *sess);
    } else {
        sess->config = config;
    }
    sess->last_used = std::chrono::steady_clock::now();
    return sess;
}

Result<SttResult> SherpaSttBackend::run_transcribe(
    SttSession& session,
    const SttRequest& request,
    const std::atomic<bool>* runtime_abort) {

    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();

    auto is_aborted = [&]() {
        return (runtime_abort && runtime_abort->load(std::memory_order_relaxed)) ||
               (request.abort_signal && request.abort_signal->load(std::memory_order_relaxed));
    };

    if (!session.valid()) {
        return Result<SttResult>::error(session.load_status, session.load_error);
    }
    if (is_aborted()) {
        SttResult r;
        r.cancelled = true;
        r.success = true;
        return Result<SttResult>::success(std::move(r));
    }

    // 1. Siapkan audio PCM float (buffer langsung atau file WAV).
    std::unique_ptr<const SherpaOnnxWave, decltype(&SherpaOnnxFreeWave)> wav_guard(
        nullptr, SherpaOnnxFreeWave);
    const float* samples     = nullptr;
    size_t       num_samples = 0;
    int32_t      sample_rate = 16000;

    if (!request.audio.empty()) {
        samples     = request.audio.samples.data();
        num_samples = request.audio.samples.size();
        sample_rate = request.audio.sample_rate;
    } else if (!request.wav_path.empty()) {
        std::error_code ec;
        if (!fs::is_regular_file(request.wav_path, ec)) {
            return Result<SttResult>::error(OperationStatus::ErrorInvalidInput,
                                            "File WAV tidak ditemukan: " + request.wav_path);
        }
        wav_guard.reset(SherpaOnnxReadWave(request.wav_path.c_str()));
        if (!wav_guard || !wav_guard->samples || wav_guard->num_samples <= 0) {
            return Result<SttResult>::error(OperationStatus::ErrorInvalidInput,
                                            "Gagal membaca file WAV: " + request.wav_path);
        }
        samples     = wav_guard->samples;
        num_samples = static_cast<size_t>(wav_guard->num_samples);
        sample_rate = wav_guard->sample_rate;
    } else {
        return Result<SttResult>::error(OperationStatus::ErrorInvalidInput, "Input audio kosong");
    }

    auto decode_chunk = [&](const float* pcm, size_t count, int32_t sr,
                            std::string& out_lang) -> Result<std::string> {
        std::unique_ptr<const SherpaOnnxOfflineStream, decltype(&SherpaOnnxDestroyOfflineStream)>
            stream(SherpaOnnxCreateOfflineStream(session.recognizer), SherpaOnnxDestroyOfflineStream);
        if (!stream) {
            return Result<std::string>::error(OperationStatus::ErrorInternal,
                                              "Gagal membuat SherpaOnnxOfflineStream");
        }
        SherpaOnnxAcceptWaveformOffline(stream.get(), sr, pcm, static_cast<int32_t>(count));
        SherpaOnnxDecodeOfflineStream(session.recognizer, stream.get());

        std::unique_ptr<const SherpaOnnxOfflineRecognizerResult,
                        decltype(&SherpaOnnxDestroyOfflineRecognizerResult)>
            res(SherpaOnnxGetOfflineStreamResult(stream.get()),
                SherpaOnnxDestroyOfflineRecognizerResult);
        if (!res) {
            return Result<std::string>::error(OperationStatus::ErrorInternal,
                                              "Gagal mengambil hasil decode STT");
        }
        if (res->lang && *res->lang) out_lang = res->lang;
        return Result<std::string>::success(res->text ? trim_copy(res->text) : std::string());
    };

    SttResult out;
    out.audio_duration_sec = sample_rate > 0
                                 ? static_cast<double>(num_samples) / static_cast<double>(sample_rate)
                                 : 0.0;

    const bool use_vad = session.config.decoding.enable_vad &&
                         !session.config.model.vad_model_path.empty();

    if (use_vad) {
        std::error_code ec;
        if (!fs::is_regular_file(session.config.model.vad_model_path, ec)) {
            return Result<SttResult>::error(OperationStatus::ErrorModelNotFound,
                                            "Model Silero VAD tidak ditemukan: " +
                                            session.config.model.vad_model_path);
        }

        std::vector<float> pcm16k = resample_linear_mono(samples, num_samples, sample_rate, 16000);

        SherpaOnnxVadModelConfig vcfg;
        std::memset(&vcfg, 0, sizeof(vcfg));
        vcfg.silero_vad.model                = session.config.model.vad_model_path.c_str();
        vcfg.silero_vad.threshold            = session.config.decoding.vad_threshold;
        vcfg.silero_vad.min_silence_duration = 0.5f;
        vcfg.silero_vad.min_speech_duration  = 0.25f;
        vcfg.silero_vad.max_speech_duration  = 28.0f; // aman di bawah window 30s Whisper
        vcfg.silero_vad.window_size          = 512;
        vcfg.sample_rate                     = 16000;
        vcfg.num_threads                     = 1;
        vcfg.provider                        = session.config.model.provider.empty()
                                                   ? "cpu" : session.config.model.provider.c_str();

        std::unique_ptr<const SherpaOnnxVoiceActivityDetector,
                        decltype(&SherpaOnnxDestroyVoiceActivityDetector)>
            vad(SherpaOnnxCreateVoiceActivityDetector(&vcfg, 60.0f),
                SherpaOnnxDestroyVoiceActivityDetector);
        if (!vad) {
            return Result<SttResult>::error(OperationStatus::ErrorModelLoadFailed,
                                            "Gagal memuat model Silero VAD");
        }

        const size_t win = 512;
        for (size_t off = 0; off < pcm16k.size(); off += win) {
            if (is_aborted()) {
                out.cancelled = true;
                break;
            }
            const size_t n = std::min(win, pcm16k.size() - off);
            SherpaOnnxVoiceActivityDetectorAcceptWaveform(vad.get(), pcm16k.data() + off,
                                                          static_cast<int32_t>(n));
        }
        if (!out.cancelled) SherpaOnnxVoiceActivityDetectorFlush(vad.get());

        while (!out.cancelled && !SherpaOnnxVoiceActivityDetectorEmpty(vad.get())) {
            if (is_aborted()) {
                out.cancelled = true;
                break;
            }
            std::unique_ptr<const SherpaOnnxSpeechSegment, decltype(&SherpaOnnxDestroySpeechSegment)>
                seg(SherpaOnnxVoiceActivityDetectorFront(vad.get()), SherpaOnnxDestroySpeechSegment);
            SherpaOnnxVoiceActivityDetectorPop(vad.get());
            if (!seg || !seg->samples || seg->n <= 0) continue;

            std::string lang;
            auto seg_res = decode_chunk(seg->samples, static_cast<size_t>(seg->n), 16000, lang);
            if (!seg_res) return Result<SttResult>::error(seg_res.status, seg_res.error_message);
            if (!lang.empty() && out.detected_language.empty()) out.detected_language = lang;

            if (!seg_res.value.empty()) {
                SttSegment s;
                s.start_sec = static_cast<double>(seg->start) / 16000.0;
                s.end_sec   = static_cast<double>(seg->start + seg->n) / 16000.0;
                s.text      = seg_res.value;
                if (!out.text.empty()) out.text += " ";
                out.text += s.text;
                if (request.on_partial) request.on_partial(s.text);
                out.segments.push_back(std::move(s));
            }
        }
    } else {
        std::string lang;
        auto dec = decode_chunk(samples, num_samples, sample_rate, lang);
        if (!dec) return Result<SttResult>::error(dec.status, dec.error_message);
        out.text              = std::move(dec.value);
        out.detected_language = std::move(lang);
        if (!out.text.empty()) {
            out.segments.push_back({0.0, out.audio_duration_sec, out.text});
            if (request.on_partial) request.on_partial(out.text);
        }
    }

    out.elapsed_ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    out.success    = true;
    return Result<SttResult>::success(std::move(out));
}

Result<SttResult> SherpaSttBackend::transcribe(
    const std::string& config_path,
    const SttRequest& request,
    const EngineConfig&,
    const std::atomic<bool>* runtime_abort) {

    auto sess = get_or_create_from_file(config_path);
    SttUseGuard use(sess, &sess->active_users, &sess->last_used);
    std::lock_guard<std::mutex> slock(sess->mutex);
    return run_transcribe(*sess, request, runtime_abort);
}

Result<SttResult> SherpaSttBackend::transcribe(
    const SttConfig& config,
    const SttRequest& request,
    const EngineConfig&,
    const std::atomic<bool>* runtime_abort) {

    auto sess = get_or_create_from_struct(config);
    SttUseGuard use(sess, &sess->active_users, &sess->last_used);
    std::lock_guard<std::mutex> slock(sess->mutex);
    return run_transcribe(*sess, request, runtime_abort);
}

void SherpaSttBackend::preload(const std::string& config_path, const EngineConfig&) {
    (void)get_or_create_from_file(config_path);
}

std::vector<ResidentModelInfo> SherpaSttBackend::resident_models() const {
    std::vector<ResidentModelInfo> out;
    std::lock_guard<std::mutex> lock(registry_mutex_);
    for (const auto& kv : sessions_) {
        const auto& s = kv.second;
        if (!s || !s->valid()) continue;
        ResidentModelInfo info;
        info.model_key = s->model_key;
        info.modality  = ModelModality::Stt;
        info.in_use    = s->is_in_use() || s.use_count() > 1;
        info.last_used = s->last_used;
        out.push_back(std::move(info));
    }
    return out;
}

void SherpaSttBackend::evict_idle_model(const std::string& model_key) {
    std::vector<std::shared_ptr<SttSession>> evicted;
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
    // Destruksi di luar registry_mutex_ memanggil SherpaOnnxDestroyOfflineRecognizer().
    evicted.clear();
}

void SherpaSttBackend::shutdown() {
    std::unordered_map<std::string, std::shared_ptr<SttSession>> copy;
    {
        std::lock_guard<std::mutex> lock(registry_mutex_);
        copy = std::move(sessions_);
    }
    copy.clear();
}

} // namespace simulacrum::engine
