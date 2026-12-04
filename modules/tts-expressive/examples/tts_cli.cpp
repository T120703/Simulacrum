#include "tts-expressive/tts_engine.hpp"

#include <iostream>
#include <string>

using namespace simulacrum::tts;

int main(int argc, char** argv) {
    TtsEngineConfig cfg;
    cfg.cache.cache_dir       = "./tts_cache";
    cfg.enable_speaker_output = false; // Nonaktifkan pemutaran speaker otomatis pada test CLI headless agar aman di CI/container

    std::string text = "[tsundere] Hmph! Jangan salah paham ya! [serious] Aku cuma mengetes suara di ARM64... [cheerful] Dan ternyata langsung jalan!";
    std::string emotion;

    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return (i + 1 < argc) ? argv[++i] : ""; };
        if (a == "--model")       cfg.model.model_path  = next();
        else if (a == "--tokens") cfg.model.tokens_path = next();
        else if (a == "--data")   cfg.model.data_dir    = next();
        else if (a == "--threads")cfg.model.n_threads   = std::stoi(next());
        else if (a == "--emotion")emotion               = next();
        else if (a == "--text")   text                  = next();
        else if (a == "--speaker")cfg.enable_speaker_output = true;
        else if (a == "--no-cache") cfg.cache.enabled   = false;
    }

    ExpressiveTtsEngine engine;
    std::string err;
    if (!engine.initialize(cfg, err)) {
        std::cerr << "Init gagal: " << err << "\n";
        return 1;
    }
    std::cout << "[TTS] Mode: " << (engine.using_mock() ? "MOCK (tanpa model ONNX)" : "SHERPA-VITS") << "\n";

    SpeakRequest req;
    req.text        = text;
    req.emotion_tag = emotion;
    req.play_to_speaker = cfg.enable_speaker_output;

    auto m1 = engine.speak(req);
    std::cout << "[Run 1] clauses=" << m1.total_clauses
              << " hits=" << m1.cache_hits << " misses=" << m1.cache_misses
              << " TTFA=" << m1.ttfa_ms << "ms RTF=" << m1.rtf << "\n";

    auto m2 = engine.speak(req);
    std::cout << "[Run 2] clauses=" << m2.total_clauses
              << " hits=" << m2.cache_hits << " misses=" << m2.cache_misses
              << " TTFA=" << m2.ttfa_ms << "ms RTF=" << m2.rtf << "\n";

    return 0;
}
