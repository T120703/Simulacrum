#pragma once

#include "tts-expressive/audio_cache.hpp"
#include "tts-expressive/prosody_planner.hpp"
#include "tts-expressive/tts_types.hpp"

#include <memory>
#include <string>

namespace simulacrum::tts {

class ISynthesizer {
public:
    virtual ~ISynthesizer() = default;
    virtual std::string voice_id() const = 0;
    virtual int32_t     sample_rate() const = 0;
    virtual bool        synthesize(const ClausePlan& clause,
                                   std::vector<float>& out_samples,
                                   std::string& err_out) = 0;
};

class ExpressiveTtsEngine {
public:
    ExpressiveTtsEngine();
    ~ExpressiveTtsEngine();

    ExpressiveTtsEngine(const ExpressiveTtsEngine&) = delete;
    ExpressiveTtsEngine& operator=(const ExpressiveTtsEngine&) = delete;

    bool initialize(const TtsEngineConfig& cfg, std::string& err_out,
                    std::shared_ptr<ISynthesizer> custom_synth = nullptr);
    void shutdown();

    bool is_ready() const;
    bool using_mock() const;

    SpeakMetrics speak(const SpeakRequest& req);

    CacheStats cache_stats() const;
    void       clear_cache();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace simulacrum::tts
