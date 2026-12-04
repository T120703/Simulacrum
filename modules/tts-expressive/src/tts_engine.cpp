#include "tts-expressive/tts_engine.hpp"
#include "tts-expressive/audio_player.hpp"
#include <iostream>

#ifdef TTS_EXPRESSIVE_HAS_SHERPA
#include "sherpa-onnx/c-api/c-api.h"
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <mutex>
#include <thread>

namespace simulacrum::tts {

namespace fs = std::filesystem;

namespace {

void shape_clause_audio(std::vector<float>& samples, float gain, int32_t sample_rate) {
    if (samples.empty() || sample_rate <= 0) return;

    if (std::abs(gain - 1.0f) > 0.01f) {
        for (float& x : samples) {
            const float scaled = x * gain;
            x = (std::abs(scaled) > 0.90f) ? std::tanh(scaled) : scaled;
        }
    }

    const size_t fade_n = std::min<size_t>(samples.size() / 4,
                                           static_cast<size_t>(sample_rate * 0.005));
    for (size_t i = 0; i < fade_n; ++i) {
        const float w = static_cast<float>(i) / static_cast<float>(std::max<size_t>(1, fade_n));
        samples[i] *= w;
        samples[samples.size() - 1 - i] *= w;
    }
}

class MockSynthesizer final : public ISynthesizer {
public:
    std::string voice_id() const override { return "mock-vits-v1"; }
    int32_t     sample_rate() const override { return 16000; }

    bool synthesize(const ClausePlan& clause,
                    std::vector<float>& out_samples,
                    std::string&) override {
        const double dur_sec = std::clamp(
            (0.18 + clause.text.size() * 0.035) / std::max(0.5f, clause.speed), 0.15, 2.5);
        const size_t n = static_cast<size_t>(dur_sec * 16000.0);
        out_samples.resize(n);

        double freq = 260.0;
        if (clause.style == ExpressionStyle::Cheerful) freq = 340.0;
        else if (clause.style == ExpressionStyle::Sad) freq = 200.0;
        else if (clause.style == ExpressionStyle::Firm) freq = 300.0;
        else if (clause.style == ExpressionStyle::Whisper) freq = 220.0;
        else if (clause.style == ExpressionStyle::Tsundere) freq = 320.0;

        for (size_t i = 0; i < n; ++i) {
            const double t = static_cast<double>(i) / 16000.0;
            out_samples[i] = 0.18f * static_cast<float>(std::sin(2.0 * 3.14159265 * freq * t));
        }
        return true;
    }
};

#ifdef TTS_EXPRESSIVE_HAS_SHERPA
class SherpaVitsSynthesizer final : public ISynthesizer {
public:
    ~SherpaVitsSynthesizer() override {
        if (tts_) {
            SherpaOnnxDestroyOfflineTts(tts_);
            tts_ = nullptr;
        }
    }

    bool open(const VitsModelConfig& cfg, std::string& err_out) {
        std::error_code ec;
        if (cfg.model_path.empty() || !fs::is_regular_file(cfg.model_path, ec)) {
            err_out = "Model VITS .onnx tidak ditemukan: " + cfg.model_path;
            return false;
        }
        if (cfg.tokens_path.empty() || !fs::is_regular_file(cfg.tokens_path, ec)) {
            err_out = "File tokens.txt tidak ditemukan: " + cfg.tokens_path;
            return false;
        }

        SherpaOnnxOfflineTtsConfig tcfg;
        std::memset(&tcfg, 0, sizeof(tcfg));
        tcfg.model.num_threads        = std::max(1, cfg.n_threads);
        tcfg.model.provider           = cfg.provider.empty() ? "cpu" : cfg.provider.c_str();
        tcfg.model.debug              = 0;
        tcfg.max_num_sentences        = 1;
        tcfg.model.vits.model         = cfg.model_path.c_str();
        tcfg.model.vits.tokens        = cfg.tokens_path.c_str();
        tcfg.model.vits.lexicon       = cfg.lexicon_path.c_str();
        tcfg.model.vits.data_dir      = cfg.data_dir.empty() ? nullptr : cfg.data_dir.c_str();
        tcfg.model.vits.noise_scale   = cfg.noise_scale;
        tcfg.model.vits.noise_scale_w = cfg.noise_scale_w;
        tcfg.model.vits.length_scale  = cfg.length_scale;

        tts_ = SherpaOnnxCreateOfflineTts(&tcfg);
        if (!tts_) {
            err_out = "SherpaOnnxCreateOfflineTts gagal memuat: " + cfg.model_path;
            return false;
        }
        sample_rate_ = SherpaOnnxOfflineTtsSampleRate(tts_);
        voice_id_    = fs::path(cfg.model_path).filename().string();
        return true;
    }

    std::string voice_id() const override { return voice_id_; }
    int32_t     sample_rate() const override { return sample_rate_; }

    bool synthesize(const ClausePlan& clause,
                    std::vector<float>& out_samples,
                    std::string& err_out) override {
        if (!tts_) { err_out = "SherpaVitsSynthesizer belum siap"; return false; }

        std::unique_ptr<const SherpaOnnxGeneratedAudio,
                        decltype(&SherpaOnnxDestroyOfflineTtsGeneratedAudio)>
            audio(SherpaOnnxOfflineTtsGenerate(tts_, clause.text.c_str(),
                                               clause.speaker_id, clause.speed),
                  SherpaOnnxDestroyOfflineTtsGeneratedAudio);
        if (!audio || !audio->samples || audio->n <= 0) {
            err_out = "Sherpa-VITS menghasilkan 0 sample";
            return false;
        }
        sample_rate_ = audio->sample_rate > 0 ? audio->sample_rate : sample_rate_;
        out_samples.assign(audio->samples, audio->samples + audio->n);
        return true;
    }

private:
    const SherpaOnnxOfflineTts* tts_ = nullptr;
    std::string voice_id_;
    int32_t     sample_rate_ = 22050;
};
#endif

struct QueuedAudioChunk {
    std::vector<float> samples;
    int32_t            sample_rate = 22050;
    int32_t            pause_after_ms = 0;
};

} // namespace

struct ExpressiveTtsEngine::Impl {
    TtsEngineConfig               cfg;
    std::shared_ptr<ISynthesizer> synth;
    AudioCache                    cache;
    std::mutex                    speak_mtx;
    bool                          ready      = false;
    bool                          using_mock = false;
};

ExpressiveTtsEngine::ExpressiveTtsEngine() = default;

ExpressiveTtsEngine::~ExpressiveTtsEngine() {
    shutdown();
}

bool ExpressiveTtsEngine::initialize(const TtsEngineConfig& cfg, std::string& err_out,
                                     std::shared_ptr<ISynthesizer> custom_synth) {
    shutdown();
    impl_ = std::make_unique<Impl>();
    impl_->cfg = cfg;

    if (custom_synth) {
        impl_->synth      = std::move(custom_synth);
        impl_->using_mock = false;
    } else {
#ifdef TTS_EXPRESSIVE_HAS_SHERPA
        if (!cfg.model.model_path.empty()) {
            auto sherpa = std::make_shared<SherpaVitsSynthesizer>();
            if (!sherpa->open(cfg.model, err_out)) {
                if (!cfg.use_mock_if_no_model) return false;
                impl_->synth      = std::make_shared<MockSynthesizer>();
                impl_->using_mock = true;
            } else {
                impl_->synth      = std::move(sherpa);
                impl_->using_mock = false;
            }
        } else
#endif
        {
            if (!cfg.use_mock_if_no_model) {
                err_out = "Model VITS tidak disediakan dan mode mock dinonaktifkan";
                return false;
            }
            impl_->synth      = std::make_shared<MockSynthesizer>();
            impl_->using_mock = true;
        }
    }

    if (cfg.cache.enabled) {
        if (!impl_->cache.open(cfg.cache, err_out)) return false;
    }

    impl_->ready = true;
    return true;
}

void ExpressiveTtsEngine::shutdown() {
    if (!impl_) return;
    std::lock_guard<std::mutex> lk(impl_->speak_mtx);
    impl_->cache.close();
    impl_->synth.reset();
    impl_->ready = false;
    impl_.reset();
}

bool ExpressiveTtsEngine::is_ready() const {
    return impl_ && impl_->ready;
}

bool ExpressiveTtsEngine::using_mock() const {
    return impl_ && impl_->using_mock;
}

SpeakMetrics ExpressiveTtsEngine::speak(const SpeakRequest& req) {
    using Clock = std::chrono::steady_clock;
    SpeakMetrics metrics;

    if (!impl_ || !impl_->ready || !impl_->synth) {
        metrics.error_message = "ExpressiveTtsEngine belum diinisialisasi";
        return metrics;
    }
    if (req.text.empty()) {
        metrics.error_message = "Teks kosong";
        return metrics;
    }

    std::lock_guard<std::mutex> speak_lock(impl_->speak_mtx);

    const auto t_start = Clock::now();
    auto clauses = ProsodyPlanner::plan(req, impl_->cfg.model.default_speaker_id);
    if (clauses.empty()) {
        metrics.success = true;
        return metrics;
    }
    metrics.total_clauses = clauses.size();

    std::mutex                    q_mtx;
    std::condition_variable       q_cv;
    std::deque<QueuedAudioChunk>  queue;
    bool                          producer_done = false;
    std::string                   producer_err;
    const size_t                  max_q = std::max<size_t>(1, impl_->cfg.max_queued_clauses);

    auto is_aborted = [&]() {
        return req.abort_signal && req.abort_signal->load(std::memory_order_relaxed);
    };

    const bool want_speaker = impl_->cfg.enable_speaker_output && req.play_to_speaker;

    std::thread consumer([&]() {
        AudioPlayer player;
        bool player_attempted = false;

        while (true) {
            QueuedAudioChunk chunk;
            {
                std::unique_lock<std::mutex> lk(q_mtx);
                q_cv.wait(lk, [&]() {
                    return !queue.empty() || producer_done || is_aborted();
                });
                if (is_aborted()) {
                    player.close_immediate();
                    break;
                }
                if (queue.empty() && producer_done) break;
                chunk = std::move(queue.front());
                queue.pop_front();
                q_cv.notify_all();
            }

            if (req.on_audio_chunk && !chunk.samples.empty()) {
                req.on_audio_chunk(chunk.samples.data(), chunk.samples.size(), chunk.sample_rate);
            }

            if (want_speaker && !chunk.samples.empty()) {
                if (!player_attempted) {
                    player_attempted = true;
                    (void)player.open(chunk.sample_rate, impl_->cfg.alsa_device);
                }
                if (player.is_open()) {
                    if (!player.write(chunk.samples.data(), chunk.samples.size(), req.abort_signal.get())) {
                        player.close_immediate();
                        break;
                    }
                    if (chunk.pause_after_ms > 0) {
                        const size_t sil_n = static_cast<size_t>(
                            (static_cast<double>(chunk.sample_rate) * chunk.pause_after_ms) / 1000.0);
                        std::vector<float> silence(sil_n, 0.0f);
                        (void)player.write(silence.data(), silence.size(), req.abort_signal.get());
                    }
                }
            }
        }
        if (player.is_open()) {
            if (is_aborted()) player.close_immediate();
            else              player.drain();
        }
    });

    size_t total_samples = 0;
    int32_t last_sr = impl_->synth->sample_rate();
    bool first_audio_recorded = false;

    for (const auto& cl : clauses) {
        if (is_aborted()) {
            metrics.cancelled = true;
            break;
        }

        std::vector<float> samples;
        int32_t sr = impl_->synth->sample_rate();
        const std::string ckey = AudioCache::make_key(cl, impl_->synth->voice_id());

        bool hit = false;
        if (!req.bypass_cache && impl_->cfg.cache.enabled && impl_->cache.is_open()) {
            hit = impl_->cache.get(ckey, samples, sr);
        }

        if (hit) {
            ++metrics.cache_hits;
        } else {
            ++metrics.cache_misses;
            std::string serr;
            if (!impl_->synth->synthesize(cl, samples, serr)) {
                producer_err = serr;
                break;
            }
            sr = impl_->synth->sample_rate();
            if (!req.bypass_cache && impl_->cfg.cache.enabled && impl_->cache.is_open()) {
                (void)impl_->cache.put(ckey, samples.data(), samples.size(), sr);
            }
        }

        shape_clause_audio(samples, cl.gain, sr);
        total_samples += samples.size();
        total_samples += static_cast<size_t>((static_cast<double>(sr) * cl.pause_after_ms) / 1000.0);
        last_sr = sr;

        if (!first_audio_recorded) {
            metrics.ttfa_ms = std::chrono::duration<double, std::milli>(Clock::now() - t_start).count();
            first_audio_recorded = true;
        }

        {
            std::unique_lock<std::mutex> lk(q_mtx);
            q_cv.wait(lk, [&]() { return queue.size() < max_q || is_aborted(); });
            if (is_aborted()) {
                metrics.cancelled = true;
                break;
            }
            queue.push_back({std::move(samples), sr, cl.pause_after_ms});
            q_cv.notify_all();
        }
    }

    {
        std::lock_guard<std::mutex> lk(q_mtx);
        producer_done = true;
        q_cv.notify_all();
    }
    consumer.join();

    metrics.total_synth_ms     = std::chrono::duration<double, std::milli>(Clock::now() - t_start).count();
    metrics.audio_duration_sec = last_sr > 0 ? static_cast<double>(total_samples) / last_sr : 0.0;
    metrics.rtf = metrics.audio_duration_sec > 0.0
                      ? ((metrics.total_synth_ms / 1000.0) / metrics.audio_duration_sec)
                      : 0.0;
    metrics.error_message = producer_err;
    metrics.success = producer_err.empty();
    return metrics;
}

CacheStats ExpressiveTtsEngine::cache_stats() const {
    return impl_ ? impl_->cache.stats() : CacheStats{};
}

void ExpressiveTtsEngine::clear_cache() {
    if (impl_) impl_->cache.clear();
}

} // namespace simulacrum::tts
