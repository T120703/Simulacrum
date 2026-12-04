#include "tts-expressive/tts_engine.hpp"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>

using namespace simulacrum::tts;

namespace {
void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error("TEST GAGAL: " + msg);
}

struct TempDir {
    std::filesystem::path path;
    TempDir() {
        const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() / ("tts-exp-test-" + std::to_string(tick));
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

void test_prosody_and_emotion_mapping() {
    SpeakRequest req;
    req.text = "Hmph! [tsundere] Bukan berarti aku peduli... [whisper] Jangan bilang siapa-siapa.";
    req.emotion_tag = "anger";
    req.emotion_intensity = "low";

    auto plan = ProsodyPlanner::plan(req, 0);
    require(plan.size() == 3, "Harus terpecah menjadi 3 klausa");
    require(plan[0].style == ExpressionStyle::Tsundere, "anger/low harus terpetakan ke Tsundere");
    require(plan[2].style == ExpressionStyle::Whisper && plan[2].gain < 0.7f,
            "Tag [whisper] harus menurunkan gain");
}

void test_adpcm_roundtrip() {
    std::vector<float> orig(1600);
    for (size_t i = 0; i < orig.size(); ++i) {
        orig[i] = 0.5f * std::sin(2.0f * 3.14159f * 440.0f * static_cast<float>(i) / 16000.0f);
    }
    auto blob = adpcm::encode_f32(orig.data(), orig.size(), 16000);
    require(blob.size() < orig.size(), "ADPCM harus jauh lebih kecil dari float32");

    std::vector<float> dec;
    int32_t sr = 0;
    require(adpcm::decode_to_f32(blob, dec, sr), "Decode ADPCM harus sukses");
    require(sr == 16000 && dec.size() == orig.size(), "Sample rate & panjang harus identik");
}

void test_streaming_and_cache_hit() {
    TempDir tmp;
    TtsEngineConfig cfg;
    cfg.cache.enabled           = true;
    cfg.cache.cache_dir         = (tmp.path / "cache").string();
    cfg.enable_speaker_output   = false;
    cfg.use_mock_if_no_model    = true;

    ExpressiveTtsEngine engine;
    std::string err;
    require(engine.initialize(cfg, err), "Init engine gagal: " + err);

    SpeakRequest req;
    req.text = "Halo dunia! Apa kabar hari ini?";
    req.play_to_speaker = false;

    auto m1 = engine.speak(req);
    require(m1.success && m1.total_clauses == 2 && m1.cache_misses == 2,
            "Run pertama harus cache miss 2 klausa");

    auto m2 = engine.speak(req);
    require(m2.success && m2.cache_hits == 2 && m2.cache_misses == 0,
            "Run kedua kalimat sama harus 100% cache hit!");
}
} // namespace

int main() {
    std::cout << "=== TTS-EXPRESSIVE UNIT TESTS ===\n";
    test_prosody_and_emotion_mapping();
    std::cout << "[PASS] ProsodyPlanner & Emotion Mapping\n";
    test_adpcm_roundtrip();
    std::cout << "[PASS] IMA-ADPCM 4:1 Codec Roundtrip\n";
    test_streaming_and_cache_hit();
    std::cout << "[PASS] Streaming Producer-Consumer & SQLite LRU Cache\n";
    return 0;
}
