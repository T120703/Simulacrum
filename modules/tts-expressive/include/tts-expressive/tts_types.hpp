#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace simulacrum::tts {

enum class ExpressionStyle : uint8_t {
    Neutral = 0,
    Cheerful,   // Tempo lebih cepat, penekanan ceria
    Serious,    // Stabil, sedikit lebih pelan
    Sad,        // Pelan, lembut
    Firm,       // Tegas, cepat-sedang, volume naik tipis
    Whisper,    // Pelan, lembut, gain rendah
    Tsundere    // Dinamis (cepat saat defensif/kaget, jeda dramatis)
};

const char* expression_style_name(ExpressionStyle s);

struct VitsModelConfig {
    std::string model_path;        // .onnx (Piper/VITS)
    std::string tokens_path;       // tokens.txt
    std::string data_dir;          // espeak-ng-data (opsional untuk model tertentu)
    std::string lexicon_path;      // opsional
    int32_t     n_threads = 2;     // Optimal untuk ARM64 low-end (2-3 core)
    std::string provider  = "cpu";

    float       noise_scale   = 0.667f;
    float       noise_scale_w = 0.8f;
    float       length_scale  = 1.0f;
    int32_t     default_speaker_id = 0;
};

struct CacheConfig {
    bool        enabled        = true;
    std::string cache_dir      = "data/tts_cache";
    uint64_t    max_bytes      = 128ull * 1024ull * 1024ull; // 128 MB LRU cap
    bool        compress_adpcm = true;                       // 4:1 dari PCM16
};

struct TtsEngineConfig {
    VitsModelConfig model;
    CacheConfig     cache;
    bool            enable_speaker_output = true;
    std::string     alsa_device           = "default";
    size_t          max_queued_clauses    = 4;
    bool            use_mock_if_no_model  = true;
};

struct SpeakRequest {
    std::string     text;
    ExpressionStyle base_style = ExpressionStyle::Neutral;
    int32_t         speaker_id = -1;     // < 0 = pakai default
    float           base_speed = 1.0f;
    bool            play_to_speaker = true;
    bool            bypass_cache    = false;

    // Opsional: integrasi langsung dengan Plutchik EmotionModel (modules/persona)
    std::string     emotion_tag;         // "joy" | "anger" | "sadness" | "surprise" | "trust" | "anticipation"
    std::string     emotion_intensity;   // "low" | "medium" | "high"

    std::function<void(const float* samples, size_t count, int32_t sample_rate)> on_audio_chunk;
    std::shared_ptr<std::atomic<bool>> abort_signal;
};

struct ClausePlan {
    std::string     text;
    std::string     normalized_key;
    ExpressionStyle style          = ExpressionStyle::Neutral;
    int32_t         speaker_id     = 0;
    float           speed          = 1.0f;
    float           gain           = 1.0f;
    int32_t         pause_after_ms = 220;
};

struct SpeakMetrics {
    size_t   total_clauses       = 0;
    size_t   cache_hits          = 0;
    size_t   cache_misses        = 0;
    double   ttfa_ms             = 0.0; // Time-to-First-Audio
    double   total_synth_ms      = 0.0;
    double   audio_duration_sec  = 0.0;
    double   rtf                 = 0.0; // Real-Time Factor (< 1.0 = lebih cepat dari real-time)
    bool     cancelled           = false;
    bool     success             = false;
    std::string error_message;
};

} // namespace simulacrum::tts
